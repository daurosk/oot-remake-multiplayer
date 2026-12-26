# Boss rooms together

Issue 109. Alex: "if two players are in the same dungeon and one walks into boss room, both players should receive the same cutscene and fight it together."

Game: main of build e0f3ccfaf50065ae (1.1.1), romfs of the same version. **Checked** means read from the game's files. **Live** means seen in the running game. Nothing on this page has been seen live yet.

Code: `lichii/hook/coop_boss.{h,cpp}` (the rooms and the rules, no emulator code; tests in `tests/lichii/boss_test.cpp`), `lichii/hook/coop_boss_game.cpp` (reads the game, moves Link, skips the intro). Message: `BOSS_ROOM`, type 50 ([protocol.md](protocol.md)).

## What the game files say

- **A boss room is a room of its dungeon's scene, not a scene of its own** (checked). `Banc/<Dungeon>/` holds one Static and one Dynamic file per dungeon; the boss, its heart container and its blue warp (`Obj_WarpPoint_A_01`) are placements in it with `Dynamic.DefaultDungeonRoomIndex` set to the boss room. So "walking into the boss room" changes no scene, and the scene name alone cannot tell it. The hook tests where Link stands instead: the dungeon's scene and a circle and height band around the room's placements.
- **The boss rush has a start point for every fight** (checked). `Banc/DreamWorld` (the boss rush) has a `StartPos` named `<Boss>Stage` for each boss, at the same coordinates as that boss's room in its dungeon (for example `GohmaStage` at 6.7 47.0 67.6, the Deku Tree's `StartPos_Get_StoneOfForest`). A moved player is put there.
- `GameBancParam` also has `DodongoStage`, `PhantomGanonStage`, `GanonStage`, `GanondorfStage` and `BossRushIntervalRoom`; those are the boss rush's, not the dungeons'.

## The eight rooms

| # | Dungeon scene | Age | Boss | Room index | Room: centre x, z, radius; height | Arrival (`<Boss>Stage`) | StartPos in the dungeon's room | Intro / outro event |
|---|---|---|---|---|---|---|---|---|
| 0 | `InsideTheDekuTree` | child | `Enemy_DungeonBoss_Gohma` | 10 | 7.5, 67.2, 37; 43 to 63 | 6.7 47.0 67.6 | `StartPos_Get_StoneOfForest` | `Dm_Deku_BossIn` / `Dm_Deku_BossOut` |
| 1 | `DodongoCavern` | child | `Enemy_DungeonBoss_Dodongo` | 22 | 24, -63, 22; 69 to 90 | 24.0 73.4 -77.5 | `StartPos_Get_StoneOfFire` | `Dm_DodongoCave_BossIn` / `_BossOut` |
| 2 | `InsideJabuJabuBelly` | child | `Enemy_DungeonBoss_Barinade` | 15 | 42.3, -110.3, 21; 97 to 118 | 42.4 102.0 -98.1 | `StartPos_StoneOfWater` | `Dm_InsideJabu_Jabu_BossIn` / `_BossOut` |
| 3 | `ForestTemple` | adult | `Enemy_DungeonBoss_PhantomGanon` | 29 | 0, -62.6, 20; 71 to 95 | -5.6 74.7 -65.8 | `StartPos_SageOfForest` | `Dm_ForestTemple_BossIn` / `_BossOut` |
| 4 | `FireTemple` | adult | `Enemy_DungeonBoss_Volvagia` | 33 | -82, 0, 38; 88 to 125 | -64.5 102.6 0.0 | `StartPos_SageOfFire` | `Dm_FireTemple_BossIn` / `_BossOut` |
| 5 | `WaterTemple` | adult | `Enemy_DungeonBoss_Morpha` | 23 | -4.5, -91.8, 20; 120 to 145 | 0.2 131.4 -87.1 | `StartPos_SageOfWater` | `Dm_WaterTemple_BossIn` / `_BossOut` |
| 6 | `ShadowTemple` | adult | `Enemy_DungeonBoss_BongoBongo` | 24 | -138.3, 37, 22; -16 to 6 | -138.3 -11.5 22.0 | `StartPos_SageOfShadow` | `Dm_ShadowTemple_BossIn` / `_BossOut` |
| 7 | `SpiritTemple` | adult | `Enemy_DungeonBoss_Twinrova` | 33 | 0, -157.8, 38; 139 to 165 | -0.7 142.2 -158.6 | none | `Dm_SpiritTemple_BossIn` / `_BossOut` |

The room circles are drawn around the room's placements (heart container, blue warp, the room's own props, doors). They are a guess at the walls: a run must show that a player standing in the room is inside, and one in the room before it is not (check 2 below). The heights stop the rooms above and below from counting (the Shadow Temple's `StartPos_SageOfShadow_BeforeBossRoom` is right above the boss room, at height 42).

**Leaving is only through the boss door (build-boss-morpha-room-0144, design-boss-darklink-morpha-0144 A1).** The circle is only for *entering*. Morpha's room (WaterTemple room 23) is a square, walls at +-20.4 from the centre, so the corners of its walkway are up to ~28 units out of its 20-unit circle: a Link standing there "left the boss room", started a new visit and was moved to the room's start, which is on one of the four islands (the tester's "players who were not targeted were put on the middle platforms"). Now a Link who was in the room stays in it while `CoopBoss::StillInside` holds: inside the circle grown by `kAnteGrow` (14) and the room's height band grown by `kAnteHigh` (6), and on the room's side of its boss door's plane (`CoopLiveEvents::BossDoorOf`, the forward turned to the room's centre as for King Dodongo's door, `kDoorSlack` 1 unit of slack). Both judges use it: `CoopBoss::Sync::Step` (no false `left`, no restarted visit, no pull) and the area rules' fight move (`Director`, `Fight::was_in`, cleared once out of the door or the scene). Out of the door: left and pulled back as before; never in (before the door): not in, pulled as before. A room with no door row keeps the circle. Log, once per stretch: `boss: <scene>: our Link outside the circle (<dx> <y> <dz>), still past the door: in the room`. Tests: `boss_test.cpp` (A1 cases: Morpha's corners, the door, King Dodongo's turned door, all eight doors), `boss_scenes_test.cpp` (build-boss-morpha-room-0144). Not proven in game: the other seven rooms' walls against their grown circles (the door plane alone bounds the way out).

Ganon's Castle (`InsideGanonCastle` room 63, `Enemy_DungeonBoss_Ganondorf`; Ganon in `GanonCastle`) is left out: it is the end of the game, not one of the eight.
The room's own logic makes Ganondorf when Link is in its area `Area_22b3` (centre 0.02 171.05 -9.23, scale 1.75 2.37 1.1), just inside the boss door (0.08 171.04 -7.01), while the quest `Defeat_Ganon` is at Step05 (read from the game's room data, 2026-12-22; not yet seen in a run). The rush's arrival point, z -11.31, is past the area: a Link put there meets no boss.

**Ganondorf's fight step stays in his castle (fix-ganondorf-navi-line-0152).** The game shows "You cannot target Ganondorf without Navi." at every ZL press while `Defeat_Ganon` is past Step04 and not past Step05 (main+0x4ad38c), in any scene. Alone, that is only his fight: the step comes after the game's safety section begins, and nothing leaves the fight but its end, a game over or a quit. A co-op Teleport out of the fight (he has no boss room of ours, so it is not refused) kept Step05, and the next autosave too. Now, outside `InsideGanonCastle`, `CrumblingGanonCastle` and `FinalBattleField`, and at our own save load, Step05 goes back to Step04 (Step06 when his death played in this save; at Step04 his door's chain is back too, since only the event that takes it off starts his intro), in GameData and in the game's manager, with and without a session (`coop_saved_fights.h`). A host's older save puts a guest's quest at Step04 too, not Step05. Log: `coop: story: quest Defeat_Ganon ... -> ...`.

## How it works

1. **Entering.** A game whose Link is in a boss room sends `BOSS_ROOM` at once and every 2 s while there, saying how far it is: "in the room" while only near (the room's circle also takes in the way to the door), "intro started" during its intro (it is past the door, which shut behind it), and "intro over" in the fight.
   - **Only past the door moves anyone (issue 148).** A player test in the Deku Tree: A came near the boss room; B was moved in, the door shut in B's game, and A, not yet through the corridor to the cutscene that shuts it, was locked out. Now only a player whose intro has started, or who is fighting, moves the others in; "in the room" alone never does. A room entered without any intro for 10 s counts as a fight in that game, but moves no one in: no event says that player is past the door. A game that joins late learns from the heartbeat whether a fight is on.
   - **Past the door is the game's own word (issue 148, second report).** An event near the room is not always the intro: the door opening, a text box or Navi on the way are events too, and the room's circle takes in the way. So "intro started" is sent only once the player is past the door:
     - Deku Tree: the game's own `InsideTheDekuTree_BossArea_ShutIn` (the flag that shut the door when it was shared) is read every frame in that scene (`CoopBoss::ShutInFlag`, `Local::shut_in`). Set while Link is in the room: past the door, at once, also with no intro (seen before). An event that ends while it is still 0 was not the intro: the wait starts again (log `that event was not the intro (not shut in the room): nobody is moved in`).
     - The other rooms (no such flag known): an intro that lasted at least 3 s (`kMinIntroUs`) and ended with Link still in the room sends "intro over"; a shorter event is not the intro. So the others are moved in at the end of the leader's intro, and their own intro is skipped to follow.
     - A player our own pull put in the room a moment ago is past the door.
     - The area rules (`coop_boss_scenes`, which move every game in the area to the room's start on an intro) hear "our game runs the intro" from these rules (`Actions::intro_here`) by the same word (boss-misc-0116): Deku at the shut-in flag; a room without one once our event there has run 3 s and still runs; never at the first event in the room's circle. Before, that first event (the door's own, still on the way) started the area rules' intro and pulled the others in while the leader stood outside (#148, and the same path in every boss room).
     - A fight that began here with no intro while nobody is past the door (no event for 10 s, or only events that were not the intro) takes its next event as a possible intro, judged the same way, not as the boss's death (unless the boss is already seen dead). Otherwise a real intro coming more than 10 s after a door event would have pulled nobody, and a 15 s one would have counted as the boss beaten.
     - Not measured: the 3 s rule outside the Deku Tree. A door or boss-key event of 3 s or more that ends with Link inside the room's circle would still move the others in early there.
     - Log: `past the door (shut in)`, `past the door (the intro is over)` or `past the door (moved in)`, then the others move in. `LICHII_COOP_DEBUG_BOSS=1` adds `shut in 0/1/-` to the phase line.
     - Autotest `gohma-movein` (A in Gohma's room, B at the entrance).
   - **No shared "shut in" (issue 148).** In the same run, after the lock-out both players loaded saves, and both were then locked out. `InsideTheDekuTree_BossArea_ShutIn` (with `ChangeENVForBoss`) was a shared dungeon flag, so the join snapshot gave every reloaded game the shut boss door. These flags say where one player is in a fight, not what the group did, so they are no longer shared: `CoopDungeon::NotShared()` (also `ShadowTemple_Level_StartBossBattle`, `InsideGanonCastle_IsEnterBossRoom` and Ganondorf's door Bool, next point). The boss beaten, its heart container and a boss door unlocked with the key stay shared. The server keeps flags only while it runs, so a group stuck on an old build gets out by restarting the server. Dodongo's and the Fire Temple's `BossGroundChange` (the arena's floor after the boss's death) are left out too: each game's own death or its beaten set sets them. A save that already holds one of these at 1 (written while an older build shared them) is mended: once per scene load, while Link is in no boss room, the hook sets them back to 0 in that game (`CoopBoss::StaleBossFlags`, log `coop: boss: <flag> was set in this save outside the boss room: cleared`).
   - **Ganondorf's chain is each player's own.** The door (`Obj_InsideGanonCastle_SwitchShutter_A_03`, 4569037702968299446) does everything in the event that takes its chain off, `Common_Dungeon_OpenDoorChainLock_UnlockGanonBossRoomMoveTo0`: chain off, door open, player carried in, `InsideGanonCastle_IsEnterBossRoom` set, then his intro. With the chain gone the door asks the plain `Common_Dungeon_OpenShutterMoveToPlusZ_Boss`, and the lattice behind it (`Obj_SwitchShutter_A_06`) stays shut, because `LockPlusZ` is constant true for this door only (`Logic/DungeonSwitchShutterBossWithChainLockSet_15e6`). Shared, the first player's chain took the way in from everyone else (a two-game run: the guest had the boss alone, the host's presses ended outside). The boss rush has the same door (14259177240930796551, lock 7934496846596328412); no other door in the game asks this event. So both doors' `IsChainLockDoorOpen` Bools are in `NotShared()`, and their locks (his castle's is 13270606936311844433; `CoopDungeon::IsOwnLock`) are no shared objects and send and take no break. The boss key is shared, so each player can open the chain. A save that holds the Bool at 1 is mended by `StaleBossFlags` too, also when the player really opened the chain (the lock asks for the boss key and never spends it, so it opens again; read, not run); a chain already gone in the loaded room comes back at the next load. The other boss doors with a chain (Forest, Fire, Water, Shadow, Spirit and their boss rush copies) keep the shared Bool: their chain event is an ordinary walk-through.
2. **Moving the others in.** A game whose Link is in the same dungeon scene, but not in that room, moves Link to the room's arrival point, 1.5 units from it by player number. It tries again every 3 s while the other player is still fighting there, at most 5 times per fight. This is also rule 4: a player who joins or dies during the fight comes back in the dungeon's scene (the game restarts a dead Link at the dungeon's entrance) and is moved in again. The pull stops when nobody has said "in the room" for 6 s, when they left, or when the boss is beaten.
   - **How Link is moved.** While an event runs in our own game, the game's own scene change takes a request (as the autotest `warp`, [testing.md](testing.md)): `Sequence_ReservedNextStartPosName` = the room's StartPos, then `Sequence_ReservedNextBanc` = the dungeon; the dungeon loads again with Link in the boss room. In free play the scene change is not taken (seen in autotest runs), so the hook does what the AI node `ExecuteActorForceSetMtx` does: writes Link's place (actor +0x31c) and calls the actor's vtable slot 0x218 = 0x4c6580(actor, 0), the engine's warp of the whole physics body ([world.md](world.md)). The scene stays loaded. `LICHII_COOP_BOSS_MOVE=matrix` always uses this one. The Spirit Temple's room has no StartPos, so it is always moved this way.
3. **The intro.** An event in the first 10 s of the fight (`kMinFightUs`) is never the boss's death. In integrate-p8, a game that skipped its intro took the next event, 0.1 s later, for the outro and sent `defeated` with nobody fighting. The first event that starts while Link is in the room is the intro (`intro started`); its end is `intro over`. A game cannot start another game's intro: a moved player's own game plays it when Link arrives (if the room starts it on entry; check 4). To leave together, a game whose intro still runs once any other player in that room has finished theirs skips the rest of it with the game's own force skip: `SeqOneShotEventRequestForceSkip` (0x32d1890) takes the event manager, and while an event runs calls 0x3b3af30 with the current event (`[[S+0xeb8] + 8 * u32 [S+0xf18]]`, `S` = manager +0x68). The hook does the same from the svc cave, every 0.5 s for up to 6 s. If no event starts within 10 s of entering (the intro was seen before), the fight has begun.
4. **The boss's death.** The next event in the room after the fight began may be the outro. Not every event is: in the integrate-p7 run (Water Temple), an event of about 6 s during the fight (Morpha's tentacle grabbing Link, most likely) was taken for the death. That game sent `defeated`, every game stopped its fight, and a player who then walked out was not pulled back. So when the object walk (`LICHII_COOP_OBJECTS=1`, the kit default) can read the boss, the event is only the death once the boss's body actors (`CoopBoss::Bodies`: the boss actor; for Twinrova also Koume and Kotake; never eggs, minions or shots) are gone or at 0 life (`CoopObjects::LastBossAlive`), or once it has run 15 s. A body actor whose life is not read makes the reading unknown, and then the old rule holds (only Morpha's life is seen read so far). Taking the room's own outro event by name would be surer, but the hook reads only the running event's address, not its name. An event that ends with the boss alive goes back to the fight (`the event is over and the boss is alive: the fight goes on`), and the heartbeat goes on while it is decided. Without that reading, the first event is the death, as before. After a real death nobody is pulled into that room again until they leave the dungeon's scene: walking out of a beaten boss room is allowed, by design (the heart container and blue warp are there, and there is nothing left to fight).
   **A boss of several bodies dies with its last body (T1, 0.15.0).** Twinrova's sisters lose life together and both read 0 at the last stage 1 hit, before the merge's flow (`SageOfSpirit_BossChange`) makes the fused Twinrova. That read as her death: `beaten_here`, the death event searched by name, BOSS_SCENE outro_start, `SageOfSpirit_BossEnd` in every game and the beaten set (warp) in the starter's (tester note 9, design-boss-twinrova-ganondorf-0144). Now `CoopObjects::BossAliveKept` keeps a boss of several bodies alive while its earlier bodies read 0 or gone and `Bodies()[0]` (the fused Twinrova) is off the walk and never read at life 0, and `BossReadDead` takes only `Bodies()[0]` at 0 as a death. The merge's own event is no death and no "long event" guess either: `CoopBossScenes::Director::StageChangePlaying` (a scene row with no death event) fills `CoopBoss::Local::stage_scene`; in the fight it starts no outro, and in the outro's wait it goes back to the fight (`a stage change of the boss: the fight goes on`). `AppearBodies` (row 361) answers as before. Tests: objects_test, boss_test, boss_scenes_test ("T1:").
   **A game that comes in during stage 2 makes the fused Twinrova by the merge's own event (0.15.0, fix-twinrova-join-stage2-0144).** A game that joins the session, comes back, or walks into the room after the merge makes Koume and Kotake with its own door event (the merge's BOSS_SCENE start went out before it was there). The games past the merge now answer its late intro_start with intro_end of the merge row too (only a game where the fused Twinrova stands now, or the merge is starting or playing); the late game marks the merge row on and, once its intro is over, no event runs and its sisters live (`boss_made`), asks `SageOfSpirit_BossChange` itself (`Director::CatchUpStage`, up to 5 tries 2 s apart): its flow makes the fused Twinrova there as in the games that were there. **What a game ran or heard before is not asked again (fix-twinrova-wipe-catch-up-0153).** After a party wipe every game remembers the merge and none is past it, so a game back in the temple with no boss made yet told a late one "past it", and a game that was away at the merge asked it in the fresh fight. Each time a game makes the sisters again in a fight that is on (a wipe, a down and back, away during the merge), it forgets the stage and asks the others with an intro_start whose `start_in_ms` is 0xfffe (`kBossSceneAskStages`): it starts nothing, and only a game past the stage now, its Link not dead (a Game Over screen still has her behind it), answers, with intro_end of the merge row. No answer: its own first stage. A Link who walked out of the room (sisters deleted alive) asks no merge at the door. Ganon's sword moment and bind are not caught up (no room, the bind is the last blow). Test: boss_scenes_test "fix-twinrova-join-stage2-0144".

Off with `LICHII_COOP_BOSS=0`. `LICHII_COOP_DEBUG_BOSS=1` logs the phase each second. Log lines start `coop: boss:`. The cave (moves and skips) is patched in only with puppets or spawns on (`LICHII_COOP_PUPPET`, as every kit has).

## One boss (rule 3)

The boss and its parts must be one object group with one owner (OBJECT_GROUP, [objects.md](objects.md) "Groups", issue 105). This branch does not touch the object code; the part lists are in `coop_boss.cpp` (`Room::parts`) for the object-groups work to use:

| Boss | Parts (actor names) |
|---|---|
| Gohma | `Enemy_DungeonBoss_Gohma`, `_Gohma_Egg` |
| King Dodongo | `Enemy_DungeonBoss_Dodongo`, `_Dodongo_Attention`, `_Dodongo_Attention_RollingCenter`, `_Dodongo_SpawnBabyDodongo`, `DungeonBossDodongo_Bullet_Fire`, `_Bullet_StrongFire` |
| Barinade | `Enemy_DungeonBoss_Barinade`, `_Barinade_Arm`, `_Barinade_Attention`, `_Barinade_Beam`, `_Barinade_Jellyfish` |
| Phantom Ganon | `Enemy_DungeonBoss_PhantomGanon`, `DungeonBossPhantomGanon_Bullet_LightBall` |
| Volvagia | `Enemy_DungeonBoss_Volvagia`, `Dm_Enemy_DungeonBoss_Volvagia`, `DungeonBossVolvagia_Appear_Sign`, `_FireBreath`, `_FireBreathField` |
| Morpha | `Enemy_DungeonBoss_Morpha`, `_Morpha_Attention`, `_Morpha_Attention_Spin`, `_Morpha_Tentacle` |
| Bongo Bongo | `Enemy_DungeonBoss_BongoBongo`, `_BongoBongo_LeftHand`, `_BongoBongo_RightHand` |
| Twinrova | `Enemy_DungeonBoss_Twinrova`, `_Koume`, `_Kotake` |

The death, heart container and blue warp then follow from the shared boss (its death replayed in every game) and from the dungeon's shared flags ([dungeon.md](dungeon.md)).

## The boss goes to the player who hurts it (issue 150)

A player test (Gohma): the boss only ever followed and attacked player 1, its owner; and after player 2 stunned it, player 2's copy was turned the wrong way and could not be hit until player 1 hit it.

**Why.** Only the owner's game runs the boss; every other game's copy is held to the owner's pose and animation. A boss is in its fight for 60 s after every hit (`boss_fight_lock_us`), and an object in a fight never changes owner, so the boss stayed with player 1 for the whole fight. Its AI in player 1's game only knows player 1's Link (the game has one player; the puppets are not targets), so it went for player 1 alone. Player 2's seed in the eye stunned player 2's copy in player 2's game (the weak point hit and chance time are in Gohma's own AI: `DungeonBossGohma.action.interruptweakpointhit`, `.interruptchancetime`), but not player 1's boss; the copy then kept being turned to player 1's boss while its own AI lay stunned, until player 1's own hit changed the owner's state.

**What changed (server, `Session::on_damage`).** A `DAMAGE` on a boss or any part of its group from a player who does not own it hands the boss root (and so the group) to that player, at most once every 8 s (`boss_hitter_cooldown_us`; 0 turns it off). The hit's effect, a stun included, is then in the owner's game, the other copies follow it, and the boss turns on the player who hurt it last: in a long fight it goes back and forth with the hits, which gives both players their turns. It is not handed over while its owner hits it too: a life drop in the owner's samples with no `DAMAGE` passed on in the second before is the owner's own hit, and for 6 s after one (`boss_owner_hit_hold_us`) the boss stays, so two players hitting in turn do not bounce it (each hand-over can jump a phase: the state carries only place, turn, animation and life). The distance rule for plain enemies is unchanged. Tested in `tests/server/session_test.cpp` (issue 150 cases).

**Stuns (hook).** A stun that takes no life showed no hit. Now a boss copy whose own game starts a stun animation the owner's boss is not playing (first word `Stun`, `Down`, `Fall` or `Faint`: Gohma's `Stun_St_Attack_Chance`, `Stun_Lp`, `Down_Start`, `Fall_St`, read from its `AS` file) sends a `DAMAGE` of 0, at most every 2 s, and keeps its own stun on screen like a hit reaction (the owner's animation from before waits 0.7 s). The server takes it like any boss hit: the boss goes to the stunner, whose own boss is the stunned one. The owner's game ignores an amount of 0. Tested in `tests/lichii/objects_test.cpp` (issue 150 cases).

**The near player (server, `Session::run_ownership`).** The owner's AI only knows the owner's Link. Off by default since gohma-sync (`boss_near_hold_us` 0; the fight keeps one owner, below). Turned on (`boss_near_hold_us` 4000000), a boss in its fight also moves to a fit player within 15 m of it and 4 m nearer than its owner for that long in a row (`boss_near_m`, `boss_near_margin_m`), not while its owner hits it and not within 8 s of the last change. So when player 1 stands back, the boss turns on player 2. Making the owner's AI target the other player's puppet was looked at and left alone: the game's target choice reads its one player actor.

**After a hand-over (on by default since branch `enemy-sync`, not proven).** The new owner's boss was a copy whose own AI phase may differ from the pose it was held to (on the floor while the pose was on the ceiling): it froze or walked in the air. The AI state (AINB) is not known, so it is not copied. An enemy that becomes ours gets bit 23 of actor +0x4a8 (set by the Mover's setter every frame, docs/world.md) cleared once, in case the game leaves it set and holds the body. This is not only a boss question: Hyrule Field moves the owner of the Peahat and other enemies often (chase, wake and distance rules), and a Peahat that never woke for either player (issue 157) fits the same frozen body, so the clear is on for every enemy that comes to us from another owner. `LICHII_COOP_OBJECTS_RELEASE=0` turns it off. The 5 s log line `release: N that became ours had bit 23 set (cleared), M had it clear, K skipped (over 64 in a frame)` says how often the bit was really left set: if N stays 0 in a run with hand-overs, the bit is not the cause.

**A boss resumed between moves gets its own refused play back (branch `volvagia-hole-handover`; unit tests, not yet seen in game).** The copy gate refuses the animations a copy's own AI asks. A boss module plays an animation once, on entering a step, and waits for its end. Volvagia was handed over in her hole ('InGroundWait') after her own 'Appear' was refused here: her AI went on in that step (plan `resume`), nothing played 'Appear' again, and she stayed underground for good. The stuck watch's re-choice asked the same verb she was in, which starts nothing. Now the Table keeps the last refused play of the put move (`NoteRefusedPlay`, cleared by the next move) and hands it to the wake path when the plan is `resume`, in a hand-over and at the session's end, for every boss, one per animation slot (the gate refuses a boss copy's every slot). Twinrova with her own start held (answered busy) gets none, as her AI asks that start again; once it was answered taken, the put move still runs in her body and gets its play. A boss whose move starts over or that chooses again gets none (row 178: Phantom Ganon's fall); a plain enemy has the Mover's own replay (issue 157). At the session's end the Mover's last lists (the owners' plays, places, removes and the idle gate) are emptied first and every copy is let go as at a hand-over (`EndWishes`, `ReleaseOurs`): kept, they put the old owner's 'InGroundWait' over her 'Appear' again each frame.

**The given-back play is not covered again (branch `fix/pr-511-r2-0152`; unit tests, the fault seen 1 in 10 hand-overs in a two-game run).** The boss table gives the play back in `Publish`, the Mover let the old owner's plays go only later in the same present frame (`Release`). When a game frame ran in between, one walk played 'Appear' and then the old owner's 'InGroundWait' over it, for good. In the other runs 'Appear' was already on the body, so nothing had to be played. Now:
- `CoopCopyGate::GiveBack` ends the old owner's plays (the list the Mover holds and the next one, which was made before too) and lifts the gate in the step that queues the play; `Release` does the same for every copy that becomes ours (`EndOldPlays`, `OldPlay`).
- Newest wins: what the boss's own AI plays between the lift and the next walk is noted (`NotePassed`), and an older refused play of that slot is dropped. One queued play per actor and slot.
- An ask refused before the lift but read after `Publish` is given back too (`NoteRefusedPlay` on a boss just made ours).
- A play the copy's own AI did make, ungated, and the owner's then covered counts as refused (`NoteCoveredPlay`): the second player leaving left her down too, her first owner's 'Appear' was lost that way.
- A play the owner's body already showed in the put move is not given back (`NoteShownPlay`): the body is a step ahead of the copy's AI, which comes after by itself. In the same run her AI's 'InGroundWait' was given back while 'Appear' was at frame 45; only the fault above hid it. Log: `its body showed the owner's in this move: not played again`.
- The stuck watch: a re-choice sets the brain verb she is in again, her action goes on in the same step and plays nothing. When the body, as ours, never showed the last play her AI asked as a copy, that play goes first, once, then the re-choice. Log: `take-over stuck: its own play '<name>' is not on its body ... played again (1 of 2)`.

**A boss handed over in the wait its old owner left it in fights on (branch `fix/pr-511-r3-0152`; unit tests, the fault seen in both games of a two-game run).** A dungeon boss's brain waits for a target in verb 1 and goes to its fight verb (12, Ganondorf 14) only when its perception finds a *new* target. When the owner's Link leaves the room, the brain of King Dodongo, Volvagia, Morpha and Bongo Bongo goes back to verb 1, and the copies follow. Made ours in that wait, our Link was in the boss's target slot already: nothing new to find, so she kept 'Wait' for good. The re-choice (at a take-over, by the stuck watch, at the session's end) set the verb she was in again, which was that same wait. Now a boss whose fight has begun (`Entry::fought`) and whose brain is in verb 1 (`LostFight`) gets its fight verb (`FightBrainOf`), at the hand-over and in every later re-choice. If no Link is in its territory, those four bosses go back to the wait by themselves. Log: `made ours in its wait for a target` and `brain 12 set, not its wait 1 again`.

**The mid-bosses in that wait (branch `fix/flare-lizalfos-takeover-wait-0152`; unit tests, from the game's AI files and players' problem reports, not yet seen in a game).** The Lizalfos, Dead Hand and the Gerudo thieves share the plain enemies' wait (`Bokoblin.brain.wait.module`), in verb 1 and in 18 (did not get home); it ends only on a new target, with the verb their root names: 12, the Lizalfos' 56. The Flare Dancer's verb 1 is only his wait before the fight; his search asks 12 once, so a copy whose ask was skipped never asks again. All of them are in `FightBrainOf` now, and an own ask of that verb counts as a fight begun. Three rules:
- Made ours in that wait after its fight began, or after its own search as a copy found our Link: its fight verb is set at once (`LostFight`).
- A boss of ours in that wait with a player in its target slot 0 for 3 s is woken too (`OldTargetWatch`). Natively it leaves the wait in the frame it finds one, so that player's wake was never made (for example, found during our own event).
- A mid-boss that nobody has come near yet is no stuck boss: the stuck watch leaves it alone. The reports' Flare Dancer lines (`'Wait'`, `brain ? owner 1`) were this wait. A Lizalfos that stands by for its fighting partner (verb 20), or cannot reach its target (44), is judged after 8 s, not 3 s.

**No hand-over in a boss's finish (server, `Session::keeps_finish`; tracker row 215).** In the owner's 0.11.8 playtest, three players' Ganon at life 0 went P2 → P1 → P4 → P2 → P1 during his finish: each copy's hit (the stab attempts) asked him over to its hitter. Each new owner's verbs then drove the other games' copies out of their own finish, and nobody could stab him. The cause was that no rule checked for a dying boss except boss turns (`next_turn`). Now every rule that moves an object asks through `ask_handover` (the hitter, boss turns, the near player, the chase and distance rules out of a fight, an unfit owner, an unready owner, a group member to its root), and that one place refuses to move a boss root, or any part of its group, while its owner's last state says life 0 or a death animation (`anim::IsDeath`). An answer to an ask made while the boss was alive, which comes back at life 0, is refused the same way in `finish_handover`. A part may still go to its dying boss's own owner (the group stays together), and a part's own death (a Bongo Bongo hand, a Barinade arm) does not hold its boss. The check reads the boss's current life, not a flag that stays set, so a boss whose next phase refills its life in the same actor (Ganondorf, Twinrova) is handed over as before once it lives again. Only an owner that leaves or unloads the boss gives it on (`drop_presence`), because no other game is running it then. This covers every boss the game flags (Gohma, King Dodongo, Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova with Koume and Kotake, Ganondorf, Ganon) and any mid-boss with the boss flag. Log: `boss finish: <actor> in <scene> at life 0 stays with player N (not to player M): no hand-over until it is gone (row 215)`, once per finish; stat `boss_finish_kept`, also at the end of the server's counts line (`coop_server: enemies: ...; boss finishes kept N`, `HostService::say_counts`). Tested in `tests/server/session_test.cpp` (row 215 cases); in game by the bridge test `tools/autotest/ingame/test_row215.py` (Twinrova's finish on the live-twinrova-room boot: the owner kills her, the copy's Link stands at her and strikes her at life 0; no hand-over, one keep line, the count rises).

## One owner for the fight, the eye guard copied (branch gohma-sync, issue 150)

A player test (2026-11-12): "Ghoma can enter stun state but have its eye guarded for one player while its eye is not guarded for another, this means only one player can attack it. Ghomas animations and height are all over the place."

**Why.** Two things together.
- *Only slot 0 was copied.* Gohma's `AS` file (`AS/Enemy_DungeonBoss_Gohma.root.asb`) has more than the body: `GuardArm`, `GuardDefault`, `GuardWait`, `Eyelids`, `Eyelid_Up`, `Eyelid_Down`, and its `AsNode` events (`AnimationEvent/AsNode/Enemy_DungeonBoss_Gohma.root.baev`) include `DisableGuard`, `OverrideReaction` and `WriteBlackboardInt__ASSystem`: the eye's guard is opened and closed by what the animation plays, on slots of its own. The Mover held a copy's slot 0 to the owner's and left every other slot to the copy's own AI. So the stun pose came over, but each game's eye guard was its own.
- *Every hand-over jumped a phase.* The hitter rule (any hit from a non-owner) and the near rule moved the boss several times a fight. Each time the new owner's AI took over from a copy whose phase had never matched (on the floor while the pose was on the ceiling, guarded while the owner's was open): the boss snapped up or down and changed what it was doing. That is the "height all over the place".

**Now.**
- *Hook.* The owner's walk reads a boss's AS slots after slot 0 (`IsBoss`; up to 8; slot array entries 0x48 apart, docs/puppet.md) and sends them as the `slots` component of its samples (19, [protocol.md](protocol.md)); a change of any slot's name sends a sample at once. A copy's Mover plays each named slot on the same slot (the play request's slot index) and sets its frame, as for slot 0, every game frame, so the copy's own AI cannot keep its own guard. Only slot 0 counts as the copy's AI taking over (wake rule, issue 157). A slot the owner plays nothing on is left alone. Log: `copy <address> plays '<name>' at frame F on slot N`.
- *Server.* A boss stays with one owner for the fight: a `DAMAGE` that takes life is passed to the owner, whose game takes it off its boss (the hit replay, as for any copy), and no longer hands the boss over (`boss_hit_handover`, false). Only a stun with no life lost (a `DAMAGE` of 0: a seed in the eye of a copy, whose stun the owner's game cannot have) hands it to the stunner, at most every 8 s, so the stunned boss is the owner's. The near rule is off by default (`boss_near_hold_us` 0). The boss therefore turns on its owner's Link more than on the other player's; that is the price of one consistent boss.
- Tested: `tests/protocol/codec_test.cpp` (the slots component), `tests/lichii/objects_test.cpp` (slots sent, a slot change sends at once, slot wishes for the copy, none for plain enemies), `tests/server/session_test.cpp` (gohma-sync case; the old cases run with the old switches).
- **Not proven** (no game run on this branch): that the copy's guard really follows its slots (if `DisableGuard` is an AI-side flag instead, the eye stays each game's own; then the next step is the AI hold for bosses, docs/objects.md), how many slots Gohma has, and the height after the one stun hand-over. Autotest `gohma-sync` (boss rush room `GohmaStage`, since no kit save is from before Gohma).

## Native boss sync (Hookshot, branches native-boss-gohma, bosses)

Goal: every boss fight the same in every game, run by the game's own code. Gohma first; the others are the same mechanism with their own lists.

**How a boss runs.** Every boss is an enemy with the engine's BSA component (brain, sequence, action; `[[actor+0x270]+0x188]`) and AI graphs in its pack (`AI/<Boss>.brain.root.ainb`, `*.brain.<phase>.module.ainb`, `*.action.<move>.module.ainb`, `*.actionseq.root.ainb`). Its brain picks a **brain verb** (the phase: Gohma's land battle, ceiling battle, wander; an event; death) and asks for **action verbs** (walk, climb, basic attack, chance time, spawn larvae). Each goes through one game function:

| What | Function | Arguments |
|---|---|---|
| set brain verb | main+0x6733b0 (13 callers) | x0 the BSA, w1 the verb, w2 force, x3 the asking node (not read) |
| request action verb | main+0xc08f0 (9 callers) | x0 the BSA, x1 a 0x60-byte request (three places, two extra values, slot, verb, flags, the asking node), w2 1 when the verb changed |

**The sync.**
- Both functions are wrapped (rows 4 and 5 of Hookshot's one hook table; `hookshot/src/hos_coop_bosses.h`). The module turns native boss sync on only when its `hookshot.exe` has both (HELLO's wrap bits) and `LICHII_COOP_BOSS_NATIVE` is not `0`; the action verbs also need `LICHII_COOP_BOSS_ACTIONS` not `0`. Off: bosses as before (the owner's animations, gohma-sync).
- The **owner's** game runs the boss. Each change of its brain verb or action is kept (`lichii/hook/coop_boss_native.h`) and sent in the boss's samples as the `bsa` component (20, [protocol.md](protocol.md)); a new one goes with the next sample (50 ms).
- A **copy** (the boss in another player's game) keeps running its own AI (perception, physics, the action graph, the animations), but once the owner's first verbs have come its own brain verb changes and action requests are skipped at the wraps (the function does not run), and the owner's are put in through the same two functions by our caller on the game's calc thread. An action is asked with the copy's own asking node, learnt from its own skipped requests. A copy whose AI names none (a resting one; a hanging Skulltula, which shares this sync) waits 30 frames from its first such wait, then asks with node 0, as the game's own node-less ask (main+0xc3290) does; its later moves go in at once, with node 0 until it names one (in the code and unit tests; not yet checked in a game). So every game runs the same phases and the same action sequences: the game's own animations, movement and attacks.
- A boss copy taking its owner's verbs is never frozen by the AI hold.
- Hits are as for every enemy (native-actors: the copy's Life step turns a hit into `DAMAGE` for the owner); the stun the owner's game makes comes back to the copies as its next brain or action verb.
- **Every change, once, in order** (branch bosses). Each sample carries the owner's newest 8 changes (a brain verb set with its force, or an action request with its "verb changed" argument), each with its `seq`, beside the state now. A copy makes every change after the newest it made, one call each, in the owner's order, so a lost sample loses no attack and no phase. While a move runs, the owner's AI asks it again with "verb changed" 0, often each time with a new place (it aims at a player who walks): such an ask gets its own `seq` but replaces the one before it of the same move and slot, so the 8 hold the starts and the newest place, not 8 places (`IsMovedRepeat`; found by reading, not seen in a game). A gap in the `seq`s is therefore no lost change. A start, a brain verb and what an old owner sent are never replaced. An older sample after a newer one is dropped. A copy that missed more than 8 starts from the state now (the brain verb, then the last action, each only when it is not so already; log `started again from the owner's state`).
- **Put back.** A copy's brain verb that differs from the owner's for about a second with nothing queued (a change the game made where no wrap sees it, or one of ours it refused) is set to the owner's again, at most 5 times per owner state (a verb the game keeps refusing is then left alone until the owner's next state; the log says so once).
- **Minions.** A boss's mid-fight minions (`CoopObjects::MinionMaker`: King Dodongo's babies `Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo` (the babies themselves, seen running and biting in run NEXT2-193, not a spawner) and `Enemy_BabyDodongo`, Gohma's fight eggs `Enemy_DungeonBoss_Gohma_Egg`, Big Octo's `Enemy_Shabom_BigOctoChild`) are made only by the game that owns their boss. They are shared like every made object; a copy boss's own create request for one is stopped (`Table::CopyMakes`), or the minion is deleted when it was made anyway. A minion's create is judged by its whole name (the create hook reads 63 bytes; 31 before boss-larva-0116, so the 42-byte spawner name never matched). Gohma's larvae keep their own rule (out of an egg, gohma-sync, above), and so do the eggs the Deku Tree places (`Enemy_Gohma_Egg`, a placement hash); the bosses' shots go through the enemy-shot rule (only the shooter's owner fires). Parts a boss makes as it loads (Attention actors, Barinade's jellyfish, Morpha's tentacle) are each game's own and follow their root.
- A hand-over (the boss changes owner) keeps the state: the new owner counts on from the old owner's `seq`, and the brain verb it sends is always the one its own game's boss is in (read from the BSA each frame), never a queued change it had not made yet. The other copies forget the old owner's last state when the owner changes, see the new owner's number and start again from its first state, so a new owner whose count is behind theirs is not ignored. When that first state goes on from the chain the copy held (below, "Twinrova hand-over"), its changes after the copy's newest are made in order instead. A resync (joiner, new owner, more than 8 changes missed) asks the owner's current action again, so that move starts over on the copy, except when that action is the one last put into the copy and its own AI ran no action since (row 149: a sword hit with no stun restarted King Dodongo's roll on the hitter's screen).

**Log.** `coop: bosses: native sync on (brain verbs wrapped, action verbs wrapped)`; per boss `coop: bosses: Enemy_DungeonBoss_Gohma: native boss sync on (BSA 0x..., ours|a copy)` and on a copy `...: the owner's verbs came (brain N): the copy's own brain is skipped from now`; every 10 s while it works `coop: bosses: ours sent N brain + N action verbs (N by plug); copies: N own skipped, N brain + N action verbs put in (N waited for a node, N asked with node 0), N busy`.

**Not proven** (nothing run yet; the hook table must have rows 4 and 5): that a copy put on the owner's verbs stays in step (timers and random choices inside one action sequence are each game's own), that an action asked with the copy's own node is safe (the node's result callbacks), that a request named through a plug (`by plug`, its places not sent) gives the copy usable places, how the Mover's animation replays and the native verbs get on together (if they fight, the Mover should stop replaying slot 0 for a boss copy that takes verbs).

**Next bosses.** King Dodongo, Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova, Ganondorf, Ganon: the same two functions; per boss its sub-actors (to be made only by the owner) and its intro and outro events (`Dm_<Dungeon>_BossIn` / `BossOut`, shared through native-world's event request wrap).

## The copy's own game runs its events and its own hit reactions (branch boss-fix, player reports #30, #31)

**Since enemy-sync phase 7 (reports/design-enemy-sync.md, "a copy is a body").** A copy of a boss or of any plain enemy is one path: held at its owner's state from the owner's first sample, its own brain's changes skipped, its slot 0 play the owner's (the copy gate). Its own time, when its own game runs its changes, is only what this section and the ones below name: our event and `kAfterEventSteps` after it, our own hit (`kReactSteps`), its own stun (row 169), a new mid-boss's start, its death. The kill switches `LICHII_COOP_COPY_BODY` and `LICHII_COOP_ENEMY_BRAIN=0` (the old posed path for plain enemies) are gone. The phase 6 removals the design lists (NoteOwnHit's 2 s, `CopiesLeavingPlace`, `NoteOwnStun`, start and wake own time for bosses) are not in the tree yet; those rules stand as written below.

0.11.0 player tests (Gohma, two to three players): "entering Gohma's room the intro plays, then control never returns" (camera stuck, teleport does nothing), and "other players can't hurt the boss; Gohma can't be stunned (slingshot, nuts)".

**Why.** Native boss sync skipped *every* brain verb change and action request of a copy once the owner's verbs had come. But the set brain verb function's callers are not only the boss's AI nodes: the game's events (the intro, the death) and the death step call it too. So in every game but the owner's, the intro's own steps for Gohma never ran and the event waited for her forever: no control. Her stun is her own AI's reaction to a weak-point hit in *that* game (`interruptweakpointhit`, `interruptchancetime`): skipped too, so a copy never stunned, never started a stun animation, and so never sent the `DAMAGE` of 0 that hands the boss to the stunner (gohma-sync); her eye hits off chance time then did nothing anywhere. Only the owner could hurt her.

**Now** (`lichii/hook/coop_boss_native.*`, module only).
- *Our event.* The boss glue tells the table every frame whether our game runs an event (`Table::SetEvent`, the player reader's event flag). While it runs, a copy's own changes run (the game's function is called as usual) and the owner's changes wait (none put in, no put-back). When it is over the copy starts again from the owner's state now (brain verb, then the last action). The owner keeps nothing of its own events (their verbs are the cutscene's, not the fight's; a copy in no event would be put in a cutscene verb) and, when its event is over, sends the brain verb the event left as a change.
- *Our own hit.* The objects walk's own-hit reading (the Life's last hit id moved, not to one we replayed) calls `Table::NoteOwnHit`: that copy runs its own changes for `kReactSteps` (120 frames, about 2 s): the stun plays in the hitter's game, its stun animation sends the `DAMAGE` of 0, and the server hands the boss to the stunner as before; after the time, the owner's state again.
- *Our own hit that took life (row 138 (2)(7), issue 238, enemy-owner-0115).* Only a hit that took **no** life (the stun, a guard, a weak-point reaction, our shot's end at it) runs the copy's own reaction. A hit whose fall the walk reads (its life the walk before above its life after the hit, `OwnHitTookLife`) is the owner's to judge: its `DAMAGE` goes to the owner, the server keeps the boss with its owner (`boss_hit_handover` off; only a `DAMAGE` of 0 hands it over), and the owner's game's flinch comes back as its verbs (`Table::NoteOwnDamage`: nothing of the copy's own runs or is made late; an own time already running, our stun, goes on). Before, every own hit ran the copy's own brain for `kReactSteps`, and each further hit again: in Revirie's 4-player 0.11.4 host log 11,230 of a copy's own changes ran this way. With three or four players hitting, each hitter's copy of the Lizalfos or of King Dodongo ran its own AI against its own Link for much of the fight (the jump slash went another way on each screen), then snapped back to the owner's state (King Dodongo twitching, frozen in his roll). Every boss, mid-boss (`Enemy_MiddleBoss_*`) and plain enemy on the native path (on by default since 0.13.0; `LICHII_COOP_ENEMY_BRAIN=0` leaves plain enemies off it) goes through the same walk reading. A life not read the walk before counts as no fall (its own reaction, as before). Log: note `our own hit took life: its owner's game reacts (the copy keeps the owner's verbs)`; the 10 s line `(N late, M hits by our shots; K hits that took life left to the owner)`.
- *A new mid-boss copy (issue 62, enemy-area-b; now enemy-sync phase 6, #238).* A copy of an `Enemy_MiddleBoss_*` boss newly seen in our walk no longer runs an own start (`RunsOwnStart` and `kStartSteps` are gone: it ran its own AI up to 10 s while its appear played, then the owner's state snapped in). It is held from the owner's first state (`held from the owner's first state`), the owner's start put in as any move. Dark Link with the mirror on (design-150-darklink-mirror-0141) is the exception: every game's copy runs its own AI for the whole fight (`a copy mirrors its own Link (mirror per game)`), see [boss-multiplayer.md](boss-multiplayer.md) "Who each boss attack goes at".
- *A mid-boss handed over during its start (#238, enemy-copy-0116).* One of ours made a copy within `kStartSteps` of its first sighting, or while its start animation plays (`PlaysOwnStart`: `Appear`), runs its own start on for `kStartSteps`; any mid-boss copy whose `Appear` still plays as its own time ends keeps running it, up to `kStartMaxSteps` (600 frames) from its first sighting. Revirie's 0.11.0 log: our Lizalfos were handed to player 1 mid-appear, took the owner's verbs at once and one stayed at `Appear` (moved 0.00), unseen on our screen while it fought.
- *Late by a frame.* The event and the hit are seen up to a few frames after the game asked its change (the walk and the glue run after the AI). A copy's own skipped changes of the last `kLookBackSteps` (12 frames) are kept and made then through the same two functions, in order, with the copy's own node.
- *The boss's own start of the fight is never skipped* (`coop_boss_scenes`, `Director::Skip`). The 0.11.0 log of a player test: the door's event was taken for the intro, its end ended the area's intro, and then Gohma's own `InsideTheDekuTree_BossAppear` in the same game was force-skipped eight times as a late arrival's. An event our game asked as the boss's own setting (an `intro_asks` name, not the flow) now always plays out, for the starter and for a follower (log `..., but our game asked it as the boss's own start of the fight: not skipped`); the flow (`Dm_Deku_BossIn`) is still skipped late as before.
- Log: the 10 s line adds `N own run in our event or after our hit (N late)`; notes `our event: the copy runs its own (the owner's wait)`, `our event is over`, `our own hit: the copy runs its own reaction`, `the copy takes the owner's state again`.
- Tested: `tests/lichii/boss_native_test.cpp` (boss-fix cases).
- **Not proven in game:** that the intro then hands control back in every game, that a seed in a copy's eye stuns her there and the hand-over follows, and that the death plays for everyone. The players' 0.11 logs were not to hand (the Gohma logs in player-logs/magloyr-20261115 are from 0.10.1, without the wraps). Check: two players, save `1. Deku Tree` (owner-saves-OoTRsaves1.0), both enter Gohma's room, both get control after the intro, each stuns her with the slingshot and hits her eye, she dies in both games.

## A non-owner's stun: our shot's end counts as our hit (branch boss-stun-c-2, tracker rows 135 and 138, issue 150)

**Seen.** 0.11.4, four players (row 138) and three (row 135): only one player could stun Gohma, everyone could hurt her afterwards, and the stunner changed (it was her owner: the last one out of the intro). In a guest's log (player-logs/alexithemia-20261118-030748, copy fight from line 165961) the guest's seed `#0x1fc7bb4f` ended on a hit 767 ms after the shot, bounced 0 times, beside her: no `our own hit` line followed, no `stunned here, said to the owner` line for Gohma in the whole log (the only one is King Dodongo's), and the 10 s line's own-skipped count kept rising.

**Why (root cause).** The boss-fix rule above lets a copy run its own reaction only after `Table::NoteOwnHit`, and the walk called that only when the boss's Life component's last hit id moved. A weak-point hit that takes no life (a seed or nut in Gohma's eye, a bomb in King Dodongo's mouth, a seed or arrow at Bongo Bongo's hand) never goes through the Life step, so the id never moved. The copy's own AI asked its stun (the weak-point interrupt's action), the wrap skipped it as any copy's own change, no stun animation played, no `DAMAGE` of 0 went out and the server never handed the boss to the stunner. Only the owner's game, whose AI runs unskipped, could stun her. Damage after the stun counted for everyone because a damaging hit does move the hit id.

**Now.** Our own shot's end is the second reading of our hit. coop_spawn's flights of ours (`Item_Bomb`, `Item_Bombchu`, `Item_DekuNut`, `Shootable_DekuSeed`, `NormalArrow`) that ended where they hit or went off (remove reason hit / exploded, the remove's place; the same ends PvP uses) go to `Table::NoteOwnShotEnd`; they are kept 20 frames (`kShotEndKeepSteps`). The objects walk asks `OwnShotNear` for every boss actor it reads whose hit id did not move, and calls `NoteOwnHit(actor, true)` when an end lies within 6 m (`kShotNearBoss`) of it. The rest is boss-fix's: the copy's skipped changes of the last 12 frames are made late (the stun), it runs its own changes for 120 frames, its stun animation sends the `DAMAGE` of 0, and the server hands the boss to the stunner. Copies only: an owner's boss (and solo play, which has no copies) never skips its own AI, so nothing changes there. A wall hit within 6 m only runs the copy's own AI for 2 s, then the owner's state again. Log: `<boss>: our own shot ended at it: the copy runs its own reaction`; the 10 s line's `(N late, M hits by our shots)`.

**Cases sharing the cause** (a stun or opening from a hit that takes no life): Gohma's eye (seed, nut), King Dodongo's bomb or bombchu in the mouth, Bongo Bongo's hands (seed, arrow; each hand is a boss actor of the walk, so this holds where a hand has a BSA of its own, else only within 6 m of his root: not proven), Phantom Ganon and Ganondorf hit by an arrow, Twinrova, Ganon's arrows, mid-bosses' stuns from a nut: covered when the shot ends at the boss. **Not covered by this reading** (no shot end of ours at the boss): a reflected boss shot (Phantom Ganon's and Ganondorf's energy ball, Twinrova's beams on the Mirror Shield: the ball is the owner's shot, a copy in the other games), the boomerang and the hookshot until the row 164 follow-up (they come back, so they never end where they hit). Now their flight keeps its farthest point (`Flight::far_at`), where it turned: where it hit or held. A flight of ours that came back (`CoopSpawn::IsReturnShot`: `Weapon_Boomerang`, `Shootable_Hook`, `Shootable_HookLong`; at least 1 m out) is given to `NoteOwnShotEnd` at that point on the walk it turns (`Sync::ReturnTurns`: it came 0.25 m nearer than its farthest, or its farthest stood for 3 walks, a hookshot's tip held), not when it is gone: it comes back up to a second or more after its hit, past the copy's 12-frame look-back (`kLookBackSteps`) for the stun it skipped. One gone before its turn was read gives it when gone. So a boss copy within 6 m of it runs its own reaction, as for a seed: Barinade's stem and jellyfish, Morpha's nucleus pulled, the Flare Dancer's core. A throw that turned within 6 m of a boss without hitting it only lets the copy run its own AI for 2 s, as a wall hit does. Test: `spawn_test.cpp` (row 164 follow-up). Not proven in a game: that a guest's boomerang stuns Barinade's stem in the owner's game.

**Test.** tests/lichii/boss_native_test.cpp (a shot's end near a copy runs its skipped stun late and counts once; far, NaN, old or on an owner's boss: nothing).

**Since enemy-sync phase 6 (fix-boss-guest-hit-kd-0151, owner 12-20 rc-0151-2: "can't throw bombs into its mouth as player 2").** Phase 6 made `NoteOwnHit` a stamp only (no own time), so a boss copy's own AI no longer runs its weak-point interrupt and its stun never plays: the DAMAGE 0 this section relied on (its own stun's) never went out, and phase 4's N4 (our no-life hit said as a DAMAGE 0 with its hit record) left bosses out. A non-owner's bomb in King Dodongo's mouth (guest log: `our own hit: no own time` at each blast, `our stuns said 0`), seed in Gohma's eye or hit on Barinade's, Bongo Bongo's or Morpha's part reached nobody. Now N4 covers bosses and parts: CoopObjects hands their whose-hit in `Seen::boss_hit_ours` (`hit_ours` stays reset for bosses, issue 133), and our game's own hit on a boss copy that took no life (hit id moved, our Link or our shot the attacker) goes to the owner as a DAMAGE 0 with its hit record (at most one per 2 s). The server keeps it with the owner (`boss_stun_to_owner`; King Dodongo's `stun_stays`) and the owner's game replays the record in its own damage step (`ReplayStuns`), so its own AI runs the weak-point interrupt and chance time and every copy follows its Down. Another player's shot copy going off on our copy is not ours: nothing said. Not covered: a weak-point hit that moves no hit id (only the shot-end reading sees it: no record to replay). Test: `objects_test.cpp` (fix-boss-guest-hit-kd-0151). In game: autotest `hs-boss-stun-gohma` (B, the copy, seeds her eye; screenshots at `b-stunN` must show her stunned in both games; then A, a copy after the hand-over, does the same).

**Since fix-owner-boss-guest-stun-0152 (owner 12-21, v0.15.1, two players over Steam relay: a guest's bomb stun on King Dodongo let only the guest hit; a guest's boomerang never stunned Barinade or the Jabu-Jabu mini-boss; the starter's stun worked for everyone).** The stun's DAMAGE 0 carried its hit record but not where the hit landed, and `ReplayStuns` put the replayed hit at the boss's origin (`Mover::Hit::at` = its position), away from the weak point (King Dodongo's mouth, Gohma's eye, Barinade's body, Big Octo's back). Probable cause, from our code only: a weak-point check that reads the hit's place misses there, so the owner's boss takes no stun. Not proven: that each boss's check reads the place (Gohma's is a reading of her `DamageParameters`, above; King Dodongo's `DodongoCommon_IsEatBomb` was not looked up and may need the bomb itself in his mouth in the owner's game). The log lines below tell: a replay `where it landed` with no `Down` after it means the place was not what was missing. Now the copy keeps the place of its no-life hit (`Seen::hit_at`, `Object::zero_hit_place`), the DAMAGE 0 carries it as `hit_at` (protocol 12's field, as a life hit's DAMAGE), and the owner's replay lands there (`LifeWrite::hit_at`, `Hit::exact`). No new message or field. Log: `stunned here, said to the owner: <boss> (hit record, hit place)`; the owner's `... its hit replayed here where it landed` (or `at its origin (no hit place)`). Test: `objects_test.cpp` (fix-owner-boss-guest-stun-0152).

## The non-owner's boss teleports and jumps around (tracker row 347, 0.12.0, branch boss-smooth-347)

**Seen.** The owner on two laptops: in boss fights the player who does not own the boss sees it teleport and jump around (Gohma; every boss assumed).

**Why (root cause).** A boss copy is put at its owner's place every frame, except while it runs its own (`CopiesRunningOwn`: our event and 2 s after it, its stun here, its start, its death, and 2 s after each of our hits or shots that took no life, `NoteOwnHit`), or while our Link is in an event beside it (CoopGuard). Meanwhile its own AI moves it in our game, and when the owner's place came back it was written in one frame (the Follower, coop_follow.h, also takes a gap past 0.75 m at once). The hit rule made this constant on the non-owner: every seed, nut or arrow that ends within 6 m of the boss (`kShotNearBoss`, issue 150), and every guard or weak-point hit, gave the copy 2 s of its own AI and then a snap back. The owner's 11-21 log (Bongo Bongo, a copy): `share placed 3 copies; off from where we put them avg 16.263 max 43.593 over 900; game calls: 0 moves`, then `the copy takes the owner's state again` and the parts were written back 14 to 44 m in one frame; each `its own stun in our game` after it did the same.

**Now** (module only, every boss, mid-boss and part on the native path; `IsBossOrPart`).
- A hit's or shot's reaction alone keeps the owner's place (`Table::CopiesLeavingPlace`, `Entry::place_until`): the copy's own verbs and animation still run (its stun, the `DAMAGE` of 0 and the hand-over to the stunner as before), but it stays where its owner's boss is. Its stun, once its animation plays (`NoteOwnStun`), our event, its start, its wake and its death still leave the place to its own game (row 130: an event's boss must not be held).
- A boss copy put again after a frame it was not put (or put for the first time) and more than 0.75 m from its owner's place is eased there over 250 to 700 ms (20 m/s, smoothstep; its turn the short way round), following the owner's boss as it moves (`coop_rejoin_ease.h`); then it is put exactly there again. Never our own boss (row 178's put-back stays one frame), never an asleep copy. Log every 5 s: `share N boss copy put(s) eased back to the owner's place (longest X m, row 347)`.
- Tested: `tests/lichii/rejoin_ease_test.cpp`, `tests/lichii/boss_native_test.cpp` (row 347 case). Solo play has no copies: nothing changes there.
- **Not proven in game.** Check (two laptops): the guest (not the boss owner) fights Gohma and shoots seeds and nuts at her; she moves on the guest's screen as on the host's, with no jumps; after a stun or a cutscene she slides back to where the host's Gohma is instead of popping there.

## A copy Gohma stuck at the intro spot (branch boss-copy, 0.11.2/0.11.3)

LANE1 autotest hs-boss-full (runs 20261115-122137 and -130255): in A's game the copy Gohma played her intro anims (`C01`..`C03-Enemy_DungeonBoss_Gohma-A-0`) at the intro spot for minutes while B owned her; B's own Gohma hung on the ceiling (`Pre_Battle_Ceiling_Turn` "(ours)", 0 brain changes). Likely the player report "Gohma sort of desynced" (#31 row).

**Why.** A owned her and her drop started A's intro. B's copy, on the ceiling, looked at B's Link (`targeting`), and the server's chase rule (issue 101) handed her to B mid-intro, although B had flagged her `unready` (its intro not played: `HavePlayedEvent.Dm_Deku_BossIn` false). Only the fight-near and hit rules looked at that bit. B's boss, still pre-battle, became the owner's state. When A's intro ended, A's copy took that state (brain verb 8, pre-battle), went back up to the ceiling, its own AI found A's Link and asked `InsideTheDekuTree_BossAppear` again, and so on.

**Now.**
- Server (`server/session.cpp`): an unready game never takes a boss by the chase rule or the out-of-fight near rule (as before for the fight-near and hit rules); `best_other` (owner gone or unfit) takes a ready game before an unready one, and an unready one only when no other is left. New rule: a boss whose owner is unready goes to a ready game at once (`boss_to_ready`): a game whose own intro began the fight there is the one whose boss is in the fight.
- Module (`Table::SetEvent`): after our event a copy still runs its own changes for `kAfterEventSteps` (120 frames, about 2 s) before it takes the owner's state, so that hand-over can come first. Note: `our event is over (its own still runs for a moment)`.
- *Ready without the intro* (`CoopBoss::Readiness`, coop_boss_game.cpp; a boss that asks her own Appear, Gohma, is ready only once it was taken here or she lost life, never by an animation: fix-gohma-one-starter-0152). A late joiner's game never plays the intro (its copy follows an owner already fighting), so by the flag alone it stayed unready for good and the hit rule refused its stun hand-over. Now a game is also ready once its own boss was seen in the pre-battle phase this visit and then out of it: the body's own animation (AS slot 0, read by the objects walk, `CoopObjects::LastBossPreBattle`): Gohma's `Sleep` / `Pre_Battle_*`. Kept until the room changes. Also ready once our boss has lost life this visit (`CoopObjects::LastBossHurt`, row 164 follow-up): a boss waits at full life, so one below it is in its fight, and our copy follows it. Before, a late arrival at any boss but Gohma (no pre-battle animation is known for the others) stayed unready for the whole fight, and the server refused its stun hand-over. A boss at full life and never seen in such an animation is ready by the flag only. Log once: `coop: boss: our boss left its pre-battle phase here: ready to own it without our intro`.
- Tested: `tests/server/session_test.cpp` (four `boss-copy-b` cases: chase/near refused while unready, an unready owner hands to a ready game, ready before nearer unready when the owner leaves, a late joiner's stun once ready), `tests/lichii/boss_native_test.cpp` (the event case waits for the grace), `boss_test.cpp` (Readiness, 2 cases), `objects_test.cpp` (BossPreBattle).
- **Not proven in game.** Check (LANE1, hs-boss-full or hs-boss-fix-gohma): A walks in first and under her; during A's intro no "now ours" in B's log while B logs "not ready to own the boss"; A's copy (if it is one) never asks `BossAppear` twice; after B's own intro (if it plays) "now ours" comes within ~1 s. A late B logs "our boss left its pre-battle phase here" once its copy follows A's fight, and B's seed stun then hands B the boss ("now ours").

## Not everyone skips the intro: the owner still in its intro (tracker row 244, 0.11.9)

**Seen.** piscesgamer97, 0.11.9, public lobby (player-logs/piscesgamer97-20261122-065909): "boss fights seem to desync when everyone doesn't skip the cutscene. Dodongo was still stuck in the pit and Gohma was slightly bugged." In the log the King Dodongo intro was played by some games and skipped by others; the boss changed owner twice during and right after it, and the copy was 16 m from the owner's place when its own intro ended.

**Why (root cause).** A game said it was ready to own the boss (`CoopBoss::Readiness`, object_presence `unready` off) by the save's `HavePlayedEvent.<intro>` flag, or once its boss left its pre-battle pose this visit, never by whether its own game was playing the intro *now*. Both are true in the middle of an intro: a save that saw the intro before (a public lobby mixes saves; a game asked to play the intro again with the others, `Director::Join`, keeps its old flag), and an intro's own animations take Gohma out of `Sleep`/`Pre_Battle_*`. Such an owner's boss is the cutscene's (King Dodongo in his pit, Gohma in her intro animations), and the owner sends nothing of its own events. So every game that skipped got the intro's boss: placed where the intro holds it, no moves, and hits on it refused by the owner's game. The server kept it there: the owner read ready, and a ready owner is never handed to a game for being ready.

**Now.** `Sync::InIntro` (an event of ours in the boss room before the fight, or within `kMinFightUs` after its start: the rest of it, such as Gohma's own `BossAppear`; never while our Link is dead) goes into `Readiness::Step` as `in_intro`: never ready then, and the boss's pose then never counts as "left the pre-battle phase". The server's `boss_to_ready` then hands the boss to a game in the fight at once; while every game is in its intro the owner keeps it, as before. The owner's own game, now a copy, runs its own boss through its intro (`Table::SetEvent`) and takes the new owner's state after it. Log: `not ready to own the boss: our game plays its intro now`, then `ready to own the boss`.

**Cases sharing the cause.** Every boss in the room table (Gohma, King Dodongo, Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova): one reading. Ganondorf and Ganon have no room in the table: see "Ganondorf goes to the player who watches his intro" below, with the mid-bosses. Solo or co-op idle: nothing sent.

**Tests.** `tests/lichii/boss_test.cpp` (row 244: Readiness with `in_intro`, Sync::InIntro). **Not proven in game.** Check (LANE1, two games): A skips King Dodongo's intro, B watches it; A's log `ready to own the boss`, B's `not ready ...: our game plays its intro now`; the boss is A's (`now ours`) within a second; A fights him out of the pit while B watches; after B's intro, B's copy follows A. Screenshots on both games.

## Entering together: a copy's own event held by its owner's motion (tracker row 130, GitHub #173, 0.11.3)

**Seen.** Two players walked into Gohma's room together; one softlocked, the other beat her. The softlocked game's log
(0.11.3): player 1 started the intro; her own game took `InsideTheDekuTree_BossAppear` a moment later, after player 1's
intro was over ("the fight is on already ..., not skipped"), with a copy Gohma. Through that whole event the objects
layer put player 1's animation on the copy (`copy ... plays 'C01-Enemy_DungeonBoss_Gohma-A-0' at frame 1.0 (its own
AI: 'Pre_Battle_Ceiling_Find')`). The event never ended (`teleport: not during a cutscene`) until player 1 killed her.

**Root cause.** Two layers drive a boss copy. The native table (`coop_boss_native`) lets the copy run its own changes in
four windows (`OwnTime`): our event and `kAfterEventSteps` after it, `kReactSteps` after our own hit, a new mid-boss's
`kStartSteps`, and its death. The objects layer did not know about these windows and still put the owner's place,
animation and frame on the copy every frame. Its event-partner rule (row 97) leaves bosses out on purpose, because the
native table "runs their own". So the copy's own game asked its own steps while the owner's motion undid them.

**Fix.** `CoopBossNative::Table::CopiesRunningOwn()` names those copies (empty while native sync is off). The objects
tick drops the owner's poses and plays for them before the Mover (`coop_objects.cpp`). The owner's remove still comes.
Log: `coop: objects: N boss copy(ies) run their own ...: their owner's place and animation wait`, then `... again`.

**Every case with the same cause** (all four windows, every boss and mid-boss with native sync):
- A copy's own intro / appear event (this report; also a late arrival's own `BossAppear` with a copy Gohma).
- The reaction to our own hit (a seed stun on a copy: the owner's animation undid the stun, a likely part of "Gohma
  can't be stunned" in the 0.11 reports).
- A new mid-boss copy's own start (issue 62: its appear undone, "stayed unseen").
- A copy's death (player report #105: its own death setting played under the owner's last motion).

Tests: `tests/lichii/boss_native_test.cpp` ("the copies that run their own now are named for the objects layer").
Autotest: `hs-boss-together-gohma` (both walk through the door at once; offline job `boss-together-a-repro`).
**Not proven in game** until that run passes on a module with this fix.

## One boss death for everyone (branch boss-fix, seed N2BTEYKM report, 0.11.2)
Before: each game's boss could die of its own game's hits. A copy took its own hits through its own Life step
and sent them to the owner as DAMAGE. The owner's game refused most of them, because Gohma holds her life at 1
outside her stun, and the copy's stun is not the owner's. So the copy died alone ("killed here, owner still
shows life: hit sent again", then "lost kill"). The owner's boss lived on, and the owner's death event was
refused ("our game did not take it (asked as InsideTheDekuTree_BossDie)", 121 times in Rev's 0.11.0 log).
Each local death dropped its own heart container. The lost-kill resend was the copy's whole remaining life in
one DAMAGE ("share damage 21"), which an owner without a weak-point gate takes at once (Barinade).
Now:
- A copy never dies of its own game's hits. `CoopBossNative::Table::HeldLifeStep` runs in the game's own Life
  step (patch 0007, after difficulty and the replayed hits). For a copy boss's Life component it leaves the
  boss at life 1. Its hits still go to the owner as DAMAGE, and the owner's game judges them. The stunner
  becomes the owner (the stun hand-over), so its hits are the game's own there.
- What the hold cuts of our game's own hit goes to the owner too (`CoopActorEvents::HeldCut`, `Sync::GameHeld`,
  `OwedHeld`). The fall the copy shows is only the life down to 1, and a hit on a copy at 1 shows none, so before
  0.15.0 only the owner could finish a boss. It is sent once, only with a hit of our game's own on that body (not a
  tick, not the sisters' shared life), and the owner's own Life step still decides (Gohma stops at 1 outside her
  eye). Log: `boss: our hit on a copy held at 1 goes whole to its owner (N its own Life step cut; ...)`.
- The owner's death kills every copy through the same step. The walk marks a copy `owner_dead` once the
  owner's samples say life 0 or its ObjectRemove dead comes (`Sync::OwnerSaysDead`). The hold is then lifted,
  and the owner's life 0 (CoopObjects `Lower`, the game's Life step) kills it the game's own way. A copy
  gone from the walk (nobody's now) is not held either.
- No lost-kill resend for a boss (`IsBoss` in the sample branch). There is nothing to resend, because a copy
  is never killed here.
- The 10 s bosses line: "N own Life steps held at 1, N let die after the owner's".
- At most `kMaxHeld` (8) copy bosses are held at once.
- A boss copy that becomes the owner (the stun hand-over) takes the old owner's life before its first own hit.
  Otherwise a copy held at 1, or one lowered by its own hits, would make one eye hit kill a near-full boss
  for everyone. The HandoverState branch sends a `LifeWrite::heal` to the old owner's life. It goes in only
  through the game's own Life step, as a negative sum (the game's heal; RouteLife), and is never written.
  Other enemies still take the lower life of the two. Log line: "ours now with less life than its old
  owner's (1 < 21): raised through its own Life step"; if the game does not take it: "share raise ... not
  taken".
- Scaling trace: "difficulty: bosses: N Life steps with damage, N damage in, N taken (boss life N%)" every
  5 s, apart from the enemies' line.
- LANE1 research (hs-boss-fix-gohma 20261115-011642, quest Get_StoneOfForest at GoToBossRoom):
  - A test `kill` (a direct life write of 0) on the owner's Gohma left her at 1 (21 -> 1). She holds her
    life at 1 outside her stun even against that write.
  - B's copy then refused every replay of the owner's life outside its own stun ("a hit the boss's game did
    not take" every 0.5 s).
  - So a copy's death cannot come from a life write or a hit outside its stun. It can only come from the
    game's own death: the owner's death brain verb, which native sync puts into the copy, plus the life 0 this
    hold then lets through.
  - NOT proven yet: the scripted seeds never stunned her, so no real kill happened in the run.

## Every player is a target, eggs hatch in every game (branch boss-sync-2, issues 150 and 178)

**Native boss sync does come on.** Row 22 of the 0.11 big run ("`native boss sync on` never came", and in the 5 runs before) was the test, not the gate: those saves were past the Deku Tree, and room L deletes Gohma while the quest `Get_StoneOfForest` is at DefeatBoss or later (reports/deku-test-b.md). In deku-test-b's run with the quest put back, both games logged `native boss sync on (BSA ..., ours)` / `a copy` and `the owner's verbs came`. The gate (HELLO's wrap bits 4 and 5 from patch 0013, `SetBossNative` in `hookshot/src/coop_hookshot.cpp`) is unchanged. The big run needs a pre-Gohma save (deku-test's save prep in the scenario headers).

**The game's own target choice.** An enemy picks its target with the game's perception search: Gohma's wander phase runs the AI module `EnemyCommmon.PerceptionTargetSearchAndSet`, her hanging battle `Common.MinimumPerceptionSetTarget`, and each egg runs `EnemyCommmon.PerceptionTargetSearchAndSet` before it hatches (`AI/Enemy_Gohma_Egg.root.ainb`). It finds actors that emit perception (`PerceptionEmitterRef`) of an affiliation the enemy targets: Gohma's and her eggs' `AffiliationParam/EnemyCommon` has `TargetAffiliations` Player (murmur3 145979025), the player's `AffiliationParam/Player` has `DefaultAffiliation` Player. The puppets had neither component, so each game's Gohma, and each game's eggs, saw only that game's own Link: the owner's boss went for the owner alone (issue 150), and an egg hatched only in the game whose Link came near it (issue 178).

(It was off in 0.11 because a game crashed with a puppet in customized gear holding the slingshot; that cause is fixed and it is on by default since the lane proof, [puppet.md](puppet.md). How an enemy chooses among the Links it sees, read from the game's AI: `EnemyCommon.SetTargetFromParceptionAndChangeBrain` / `EnemyCommmon.PerceptionTargetSearchAndSet` take a Link its senses perceive inside its territory and keep it while it stays perceived (`DontUpdateIfSameTarget`, `TrackTarget`) until it is defeated or leaves; in battle `EnemyCommon.BattleCommon` pushes the last attacker into its memory (`ExecuteMemoryPushLastAttacker`). No threat table: first seen, sticky, and a hit draws it. In a boss fight the larvae and Baby Dodongos are shared out among the players instead: [boss-multiplayer.md](boss-multiplayer.md), "The small enemies of a fight".) **Only players who can be fought.** A teammate who is downed or spectating, or whose PLAYER_STATUS is away (paused, in a menu, loading, in their own event or talk, dead; `proto::status::away`, the same set PvP never hits) has their puppet's perception switched off in every other game with the game's own switch (`coop_dbno_body.h`, `UnseenWhy`), and back on when they play again: an enemy never sticks to an idle player's puppet or attacks a player mid-talk. Log: `the game's perception emitter off for player N's puppet: they are <why>` / `on again ...: they are back`. (Decision for the owner: real AFK players stay targets in some games; here they do not.) The puppet pack can give each puppet the player's `AffiliationRef`, a `PerceptionEmitter` of its own (the player's param without `AdvancedEmitters`: `AimTerror` is worked by the player's aiming code) and a body-less `Physics` component (InterestSpotActor's: a `ProjectBase` physics param with an empty controller set, as every logic-only perception emitter in the game has one). The puppet still collides with nothing. `tools/puppet_pack/build.py` (`PERCEPTION_SOURCE`, `add_perception`), on by default (`--no-perception` builds the pack without it). So in the owner's game Gohma's own perception can pick player 2's puppet, and the copies run her moves toward player 2 through the native verbs; after a stun the owner's next turn and walk name player 2's place, so player 2's copy turns to player 2 (the second half of issue 150), with no target written from outside.

**Guards never see a puppet.** The stealth guards (`AffiliationParam/NpcSecurityGuard`: `Npc_Hylia_Soldier_SecurityGuard`, the castle's child soldiers `Npc_Hylia_Soldier_0NN_Child`, `Npc_Gerudo_*` and `Npc_Gerudo_FortressGuard`, 37 actors) target Enemy and Player, and their AI (`NpcSecurityGuard.SetIsObserve`, `brain.prioritySecurity`) takes any perceived emitter with `IsAffiliationPlayer` as Link: a puppet in view would catch this game's Link. Read from the game's data, nothing keeps them apart from the enemies: every enemy's `TargetAffiliations` is Player alone (EnemyCommon, Enemy_Dodongo, the scrubs), and the sight filters are physics sub-layer masks (`Phive/Config/PhiveConfig.byml` in the Bootup pack, `SubLayerHitMaskSensorCollection`): the eggs' `PerceptionFilterPlayerOnly` is mask 2 (the `PerceptionPlayer` sub-layer alone), the guards' `PerceptionFilterNone` is 0x41803FFF, which has that bit too. So the pack makes each puppet twice: the perceived one under its usual name and a quiet copy with no perception (`CoopPuppet_ChildQuiet`, `CoopPuppet_AdultQuiet_Red`, ...; `quiet_name`), and lists in `coop_puppet.json` the scenes whose placements (Banc) have a stealth guard (`guard_scenes`: `quiet_scenes` and `guards`; in the game's data `GerudoFortress_Adult` 19 guards, `HyruleCastle` 13, `GerudoValley_Child` 1). There the hook makes the quiet copies (`Planner::ActorFor`, `PackQuietScenes`, `QuietActor`): the guards see only this game's Link, as before, and so do that scene's enemies (Gerudo Fortress's thieves). A pack without `quiet_scenes` (older, or `--no-perception`) has no perceived puppets, so nothing changes with it. Log: `coop: puppets are seen by enemies; quiet puppets (no guard sees them) in ...`.

**Who else now sees a puppet** (every `AffiliationParam` whose `TargetAffiliations` has Player, from the game's data): enemies and bosses (`EnemyCommon`, 157 actors; `Enemy_Dodongo`; `Enemy_Scrub_ForestStage`, `Enemy_Scrub_Business_Seed`): wanted, they may go for any player (a puppet has no body, so a hit passes through it; grabs on a puppet are in the big-run list). `NpcSkulltula` (the cursed Skulltula family, `Npc_Hylia_MSP_Default`): turns to a puppet, no event of its own on sight. Animals (`AnimalDomestic`: cuccos, dogs, cows; `Neutral`: horses, frogs, fish, birds, squirrels, rats, butterflies, fairies): flee from or follow a puppet as from Link, cosmetic. Townspeople (`NpcCommon`) and Navi target nothing: no change.

**Hatching in every game.** The copy of an egg in another player's game runs its own AI. With the puppets perceived, the owner's egg and the copies hatch through the game's own path when any player comes near. The owner's game shares its larva as before (`OBJECT_SPAWN` of a made id, the egg's `OBJECT_REMOVE` gone). A game whose own copy egg hatched first keeps its own larva (`Sync::CopyHatch`: a larva within `kHatchReachM` of a copy egg on the walk, or one that left alive within `kHatchWindowUs`), and when the owner's larva's `OBJECT_SPAWN` comes within `kOwnHatchWaitUs` (10 s), that larva takes ours as its copy (`Sync::OwnHatchling`): nothing is deleted, no second larva is made. None within the wait: ours is ended through the game's removal (`Sync::Removes`, as an ended copy egg), never shared, so each game has one larva per egg: shared as ours it made two (ours in the owner's game, and the owner's own when that egg hatched later; review-boss-sync). The owner's larva then comes as its `OBJECT_SPAWN` whenever its egg hatches. Log: `hatched here out of a copy egg (waits for its owner's)`, then `our own hatchling is player N's` or `no owner's hatchling came for ours, ended`. When the owner's egg hatched first, our copy egg is ended and the director makes the owner's larva, as before.

**Not proven** (no game run on this branch): that a quiet puppet is made in the guard scenes and no guard reacts to it (castle courtyard with player 2 in a guard's view: player 1 is not caught), that the puppet's perception components load with no body (the pack loads and the puppet still spawns; check `CoopPuppet_* spawned` and no crash on entering a room with enemies), that Gohma and the eggs then react to a puppet (the owner's log: Gohma turns to player 2 with player 1 standing back), and that the copy's walk after a stun faces player 2.
- Tested: `tools/puppet_pack/tests/test_puppet_pack.py` (the puppet's components and files, no player physics or emitter, the source pack's checks), `tests/lichii/objects_test.cpp` (our own larva out of a copy egg taken by the owner's, on the walk or just left; a far larva not taken; too late not taken).

## Boss cutscenes (Hookshot, branch boss-cutscenes)

A boss's intro and death play for everyone in the **boss's area** at the same moment, through each game's own event start; everyone else only reads a chat line. The rules are in `lichii/hook/coop_boss_scenes.h` (pure, `tests/lichii/boss_scenes_test.cpp`); `coop_boss_game.cpp` feeds them our game's own event requests (Hookshot's event request wrap, `HOS_COOP_WRAP_EVENT_REQUEST`, which names every event the game asks for) and does what they say. Messages: `BOSS_SCENE` and `BOSS_HEART` ([protocol.md](protocol.md), "Boss cutscenes"). Where the wrap is not in the game (the emulator), the older rules above stay as they were. `LICHII_COOP_BOSS_SCENES=0` turns it off.

**The names the game asks (boss-intro, 2026-11-14).** The wrap names the *event setting* the game asks for (RSDB `EventSetting`), not always the flow that plays. Gohma's own logic (`DungeonBossCommonParam`, `EventStartParameters`) asks `InsideTheDekuTree_BossAppear` (the `Boss_Appear` entry of `Get_StoneOfForest`), and that flow plays `Dm_Deku_BossIn` as a sub-event the wrap never sees: in the 0.11 run the old rules saw the intro, but the area rules never did, and B never played it. Each boss in the table now also lists the settings its logic asks (`intro_asks`, `outro_asks`): Gohma's appear and death (`InsideTheDekuTree_BossDie`, `_DreamWorld`), and every boss's death setting (Dodongo `Get_StoneOfFire_DefeatBoss`, Barinade `Get_StoneOfWater_DestroyBoss`, Phantom Ganon `ForestTemple_SageOfForest_PhantomGanonDefeat`, Volvagia `SageOfFire_DefeatBoss`, Morpha `Demo_SageOfWater_BossDefeat`, Bongo Bongo `ShadowTemple_BossWin`, Twinrova `SageOfSpirit_BossEnd`, Ganondorf `InsideGanonCastle_Dungeon_BossDie_1`, Ganon `InsideGanonCastle_Dungeon_BossDie_2`; Ganon's `..._Boss_GetMasterSword` at 1% life is mid-fight and not listed). The other games still play the flow (`Dm_*_BossIn` / `Dm_*_BossOut`, the movie), not the setting, which would start the fight's own steps again in their game. The log names the flow: `Dm_Deku_BossIn: our game started it: ... (asked as InsideTheDekuTree_BossAppear)`.

**Gohma's intro is not asked by name at all (0.11 runs, 2026-11-14).** With every request logged (`coop: boss: the game asked the event '...'`, `LICHII_COOP_DEBUG_BOSS=1`; since fix-phantom-intro-replay-0152 an event refused every frame is said once, again only when who refused it changed or it was taken in between), Gohma's game asked only `InsideTheDekuTree_BossArea_ShutIn` (the door) in the boss room; neither `InsideTheDekuTree_BossAppear` nor `Dm_Deku_BossIn` went through the wrap, and a search of the running event for the flow names found nothing either. The older rules above see the intro anyway (`intro started (Dm_Deku_BossIn, after the wait)`, or past the door during the intro) and the boss's death (`boss beaten`): those readings (`CoopBoss::Actions::intro_here` / `beaten_here`) now go to the area rules as an event seen with no name (`our game runs Dm_Deku_BossIn (seen without a request naming it)`). Such a find starts only a fresh intro (no fight known, none beaten here) or the death of a fight not over, in the boss's own scene; a door's event before the door tells nothing.

**Test kill.** The autotest's `kill` gave a boss its whole life as a replayed sword hit, which the boss's damage rules refuse outside its weak point (Gohma on the ceiling: life stayed 21, no death). A test kill now goes straight into the game's Life step (patch 0007, `LifeWrite::direct`), so the game still runs its own death and its death event. Seen in game: the Life step took Gohma from 21 to 1 and no further (the game keeps her at 1 outside her weak point and chance time), so she does not die from a test kill; only a weak-point hit during her stun finishes her.

**A non-owner's finishing hit (boss-intro).** A hit on a copy reached the owner as an amount only, and the owner's replay put a Kokiri Sword hit (`kHitTemplate`) at the boss's feet (actor position + 1). Gohma's damage (`Life/DamageParameters/Enemy_DungeonBoss_Gohma`: `CalcWeakPointActorDamage`, a `HeadshotDamageParameters` check against the bone `Eyelid_Down`, radius 1.0, hit radius 0.5) is judged from where the hit lands, so such a hit never counted as her eye, and she held at life 1. Now a boss copy's walk reads one named field of its game's own new hit: the hit's place in the record (Life +0x27c; the Life's last hit id at +0x1b18 moved, not to an id we replayed; finite and within 12 units of the boss, `CheckedHitPlace`). `DAMAGE` carries it (`hit_at`, protocol 12). The owner's replay is still its own template hit, landing there (`exact`), and the owner's game's own damage step (the Life step, `0x49d8c0`, which takes the hit record; the headshot test is the game's damage calculator for those parameters, address not looked up) judges it against its own Gohma. Nothing else of the hitter's game is copied. The place is kept only with the life drop of the same walk while the boss is a copy, and dropped with the sum (sent, or owner change). A boss's life is never written when its game refuses a replayed hit (the 400 ms life write stays for other enemies). The test kill (`direct`) goes through the Life step or does nothing. The older rules tell the area rules a death (`beaten_here`) only when the walk read the boss gone. Scenario: B stuns Gohma with the slingshot (she goes to B), A hits her in the stun (a non-owner's hits), then the kill.

**A short weak point and a late hit (B-OPEN).** Row 178 holds another player's hit on our boss while its own game takes no hit (`HitGuard::TakesNoHit`): life only, through its Life step, no reaction. A non-owner sees the boss late (their copy is shown `BehindUs` behind the owner) and the `DAMAGE` takes the line back, so a hit on a weak point that is open for a moment (Bongo Bongo's eye, a stunned boss getting up) often reached the owner just after it closed, and only the owner's own hits made the reaction. Now the owner keeps its own boss's guard reads for 1.5 s (`Sync::NoteOwnGuard`, changes only). A held hit whose boss was open at some time in the last `2 x BehindUs(hitter) + 100 ms` (at most 1.5 s; `Sync::OpenLately`) is replayed after all, with bit 6 of the Life's flags (+0x1d18, the game's own "hit through invincibility") set with the write and cleared at the next game frame (`CoopHitReplay::Hit::through_guard`); a bit 6 the game set itself is left alone, and our own bit 6 is not read back as the boss being open (`Replayer::IsOpened`). A boss whose guard was not read since the window began is not let through. Log: `closed now, open N ms ago or less (B-OPEN): replayed through its invincibility`. A stun with no life (a Deku Seed in Gohma's eye, `Sync::ReplayStuns`) gets the same bit when the boss takes no hit now but was open in that window (looking back `kStunReplayUs` more, as the stun is replayed that late), so the game does not skip its record. `LICHII_COOP_BOSS_LATE_OPEN=0` turns it off. A boss whose rigid bodies are all in no-hit mode may still skip the record (its Life step waits for contact): not known without a game run.

**A sword hit that hangs Ganondorf (ganondorf-hang-0153).** Ganondorf's and Twinrova's `InterruptSmallHit` is the shared module `Bokoblin.action.interruptsmallhit`: it ends when the animation `SmallDamage` has played. Their animation tables have no `SmallDamage`, so the verb never ends (seen in a game for Ganondorf: a test hit while he hovered in `BasicAttack_Loop` left him in verb 134 for the rest of the fight; Twinrova read from the files only). His guard reads open in the air, so row 178 does not hold such a hit. Now the hit runs the game's own damage step on the owner's boss (flash, sparks, sound, life), and the reaction's action request (verb 134 or 135) is changed to his own `Provoke` (verb 80), which ends when its animation has played; both bosses have it (`Table::JudgeReaction`, `ProvokeInstead`). So are the repeats his AI asks every frame, also for a reaction the game took in the first frame after a down. The down's animation name can stay, as the reaction plays none: after 3 s of the reaction asked with no other move between, it is changed too. In the first 3 frames of a down's own request the reaction is left out instead (answered as taken), so it cannot end the down. After a knock-down we asked was taken and until its fall is seen, the reaction goes to the game as the fall's own repeat (`KnockFallRepeat`, verb 139), so the fall runs on until it is seen; it is left out only if it cannot be given that way. A reaction still asked with its interrupt flag after that is let in as before: by reading it cuts the fall, and he stands up to 3 s before the Provoke. The copies are sent the Provoke. All these asks count for the stall check. Log, once per hit: `past its down: its reaction (verb 134) that never ends, its Provoke instead`. Not proven in a game: that he laughs once and goes on, that the node that asked the reaction stops when the Provoke has ended, and what the hit shows on both screens. The play-test hit is refused there (`CoopStrike::OutOfReachWhy`). Phantom Ganon, Gohma and Volvagia have the animation; Ganon, Bongo Bongo, Morpha, King Dodongo, Barinade, Kotake and Koume have small hit modules of their own. King Dodongo's, Morpha's and Bongo Bongo's `InterruptMediumHit` is that shared module too, but no cell of their `ExternalDamageReaction` tables (nor of Ganondorf's and Twinrova's) asks it. Twinrova's table asks no small hit either: only the light beam's `InterruptWeakPointHit`; she is covered in case another path asks it. His life stopping at 14 of 70 is the game's: only the end of a down at 14 or less opens the last phase.

**Not proven (read this before trusting the hit place).** That Gohma's weak point is judged from the record's hit place is a reading of her `DamageParameters`, not of the game's code: the headshot calculator was not looked up (no lifted C of the game is kept on this PC). And the place only helps if the owner's Gohma has her eye where the copy's had it: the headshot check radius is 1.0, so a copy whose pose lags the owner's by more than about 1 unit sends a place that misses the owner's eye, and the hit is still refused. The big run decides it: the owner's log `copy ... replays a hit of N (id ..., where it landed in the hitter's game)` followed by her life falling. If the line comes and her life does not fall, look up the headshot calculator (the caller of `CalcWeakPointActorDamage` in the next build's lifted C) and send the place relative to her eye bone (`Eyelid_Down`) instead of a world place.

A copy that dies in its own game (its hit judged lethal there, refused by the owner) starts no shared death: the area rules take a death seen with no name only from the boss's owner (`Local::boss_ours`, from the object walk: `CoopObjects::LastBossOurs`); a copy waits for the owner's. A hit place read a walk before its life drop is kept 200 ms for it (`kHitPlaceKeepUs`).

- **The area** is the boss room and the room before its door: the room's circle grown by 14 units and its height band by 6 (`kAnteGrow`, `kAnteHigh`; a guess at the antechamber, check it in game). Ganondorf has no room in the table, and a boss rush stage (`GohmaStage`...) is not the dungeon's scene: there the area is the starter's scene within 30 units of the starter, and nobody is moved. Ganon's area is his whole field (`FinalBattleField`), and nobody is moved there either.
- **Late on the last field (design-final-intro-late-0153).** Ganon's intro is not shared, only the phase of his fight is. Every game plays its own (`InsideGanonCastle_Dungeon_BossAppear_2`, asked by the field's own `EventRequestActor`): that flow is the only maker of the game's fight (the quest's step, Ganon's body, the Master Sword out of the pouch). It is told to the others, never held for a shared start, joined or skipped (`Boss::own_intro`). Its `intro_start` asks "which stages are you past?": a game on the field whose second half stands now (`CoopObjects::LastBossOnWalk`), or whose sword scene is starting or playing, answers `intro_end` of the fight and of the sword moment (row 11). The late game then asks `InsideGanonCastle_Dungeon_Boss_GetMasterSword` through its own Ganon as soon as its intro is over (`CatchUpStage`, at most 5 asks, 2 s apart), and that flow sets the step, gives the sword and makes the second half there. After a party wipe no second half stands, and a game whose Link is dead (still on the Game Over screen, the second half behind it) tells no stage, so nobody is sent to the sword scene early. We write no quest step, flag or item. Log: `we are past it here: told player N too` (the party), `the others are past it ... asking it here` (the late game). His death heard before a game has his second half (it is in the escape, loading, on the field in its first half, or in its own sword scene) is kept, not asked: asked then, the ending has no body to run through. The sword moment counts as past at once, so that game asks it after its own intro even when nobody is left to answer, and `InsideGanonCastle_Dungeon_BossDie_2` follows once the second half stands with no event running (`DueStep`): intro, sword scene, death, ending, no fight. A game where his death plays now also answers a late `intro_start` with it. While it is kept only the second half is named dying (`CoopBoss::DyingBodies`). It is dropped in any scene but `CrumblingGanonCastle` and `FinalBattleField`: a player elsewhere in the world fights Ganon later. It is dropped at the title screen too (the next file may be another one), and when a player whose game played that death starts the fight again. Log: `kept, asked here once it is`. If the sword scene is never taken (5 asks), that player fights their own Ganon. Not proven in game: that the sword scene is taken with the first half at full life. Tests: `boss_scenes_test.cpp`.
- **Intro.** The first game whose own game takes the intro event (`Dm_<Dungeon>_BossIn`) is the starter: it sends `BOSS_SCENE` intro started. Every game in the area asks its own game for the same event at once (the live-event requester, as shared story cutscenes; it waits up to 3 s for a free moment) and its Link is put at its own spot of the room's start (`ArrivalFor`, 16 spots), so nobody is left behind the door when it shuts. The starter is never moved. Two games that start it together: the lower player number leads in both.
- **One start time (design-boss-rally-0151 P-D).** The starter's game holds its own intro ask at the event-request wrap and sends intro started with `start_in_ms` = its largest round trip to the area's members + 150 ms (at most 600). At that time every game of the area asks the event: a game whose boss is made asks the flow; a game with no boss made is not moved and asks nothing: its player gets the line "walk in through the boss door" (boss-door-2; the old way, put at its `ArrivalFor` spot in the room and the appear setting (`intro_asks`) asked there, only with `LICHII_COOP_BOSS_ROOM_ASK=1`). Only the starter's intro end ends the others' intros; a non-starter's end and a nameless event end nobody's. A player who arrives after the start and whose game has the boss stands at the door with a chat line until the starter's end, then is moved in; one whose game has not made it gets the "walk in" line at once and is not moved; one already past the door is left alone. A death is the same: the game that takes the death event holds it, and every game of the area asks it at the shared time; a held death not taken 1 s after that time is asked again at once. A copy's own ask of its boss event passes once per owner ask (C1); a copy that asks first sends it to the owner, who starts it for the area (C2); a skip skips the others' cutscene only when both started within 2 s (C3); a cutscene played 60 s ago or less is skipped, not replayed (C4). If the held ask is not taken 3.5 s after the start, holds are off for the rest of the run. **A held appear setting is asked through its room's asker (fix-held-intro-asker-0153).** The room's `EventRequestActor` asks its setting again while it is refused, so at the shared start its own ask and ours race. Ours was by name, with no starter actor. In the run where ours came first (Phantom Ganon, 12-24) the event was taken but never went on to `Dm_ForestTemple_BossIn`: the starter stood in a black screen for good, and nobody had a fight. In a Volvagia run the asker's own ask came first and the intro played. Now ours goes through that asker's performer (`CoopBossScenes::StarterAsker`, places from `BossDoors()`; `Requester::WantByAsker`), so either way the asker is the starter; no asker there: not asked. King Dodongo, Phantom Ganon, Volvagia, Morpha, Bongo Bongo and Koume and Kotake go this way. Barinade's is her door's own ask and is never held, Gohma's is asked by herself, Ganon's is each game's own. Not seen in the game yet. Tests: `boss_scenes_test.cpp`, `boss_ask_test.cpp`.
- **A fight all have left is over (boss-fight-reset).** The fight's record used to end only with the boss's death, the host's save load or the session's end: after everybody walked out, or a party wipe and Try Again, the next Link at the door was taken for a late arrival and the retry had no shared start. Now every game, also one elsewhere, keeps who is in each fight (`Director::Settle`): our own Link by the boss door's plane, the others by `BOSS_ROOM` (`intro_start` or `intro_end`: in; `left`: out; `in_room` alone: by where presence shows them, in while that is not known) and by `PLAYER_LEFT`. A dropped connection (`timed_out`) stays in for the 30 s the server keeps the seat, or until presence shows the player elsewhere: they may come back inside the running fight. When somebody was in and nobody is any more, the record goes back to none with its stages and the intro's 60 s replay time. A player in a load or a menu is silent and stays in; the title says `left` at once, the load after a death once our dead Link has had no scene read for 1 s (`kDeadLoadUs`; a single frame that cannot be read, as may come in a bottled fairy's revive, does not count), both in `Sync::Step`, so a wipe counts also when the game puts the Links back inside. A fight in a boss rush stage (`DodongoStage`) is judged as Ganondorf's. Ganondorf has no room and no `BOSS_ROOM`: a player counts as in within 60 units of the starter in his scene, so a wipe there whose retry starts nearer than that is not seen for the other players; and one still fighting farther than that from the starter counts as out, so a fight could end early in the record. With no `BOSS_ROOM` there, only his starter is known to be in once out of sight: a joiner who fights on alone and whose connection drops is not kept for the 30 s. A dead Link counts as in until its own load: when one player is back past the door before the other presses Try Again, the fight was never empty, so there is no reset and the intro is skipped, as before. Ganon's intro is each game's own and needs none of this. Not proven in game: the retry itself. Tests: `boss_scenes_test.cpp`, `boss_test.cpp` ("boss-fight-reset").
- **Mid-fight stage changes at one time (E2).** Twinrova's merge and Ganon's sword and bind moments start like an intro: the owner's game holds its own ask and sends the start with `start_in_ms`, and every game of the area asks the event by name at that time. A copy that asks first sends it to the owner (C2). A held stage change not taken 1 s after the start is asked again at once, never dropped. Not proven: that the game asks a refused stage change again. Tests: `boss_scenes_test.cpp`.
- **Skipping (decided):** every intro ends when the starter's ends, played out or skipped: the others' games then skip the rest of theirs (the game's own skip). A player who skips alone just waits in the room; the boss itself starts with its owner's fight (native boss sync). So "all in the area skipped" and "the starter skipped" both end it for everyone, and nobody is ever held in a cutscene by a slower player.
- **Late arrivals** go straight into the fight: a game whose own intro starts while the area's fight is on skips it at once (a game that never heard the start, as one that joined the session later, is told by the games already fighting). One who stands in the area outside the room during the fight is moved in (3 tries).
- **Never past the door of a boss our game has not made (row 361).** meeshmouse, 3 players: the host and player 2 fought Barinade while player 3's room was empty. Every boss placement but Gohma's (and the merged Twinrova's) is `IsIntendedForEventAppear` (romfs `Banc/<dungeon>_Static`): a game has the boss only once its own game ran the boss's appear setting. Jabu-Jabu's boss shutter asks `Get_StoneOfWater_BossAppear` both ways (`NomralEvent`, `ShutterEvent`), King Dodongo's `Get_StoneOfFire_AppearBoss` makes him with a create request (`EventWaitForActorPresence`), and the others are `ForestTemple_SageOfForest_PhantomGanonAppearance`, `SageOfFire_BossAppear`, `Demo_SageOfWater_BossAppears`, `ShadowTemple_BossAppear` and `SageOfSpirit_BossStart` (Koume and Kotake). The intro movie alone (`Dm_*_BossIn`, the flow the others play) did not make King Dodongo (kd-roll run 074938), nor did a place into his room (runs 070704-080820). The area's move (intro and fight) and the older dungeon-wide pull put a Link past that door, so that game never made its boss. Now (`CoopBoss::AppearBodies`, `MayMoveIn`) a Link is moved in only when our walk reads the room's appear bodies alive (`Local::boss_made`); otherwise the log says `not moving in ... walk in through it` once per fight, and the joiner walks through the door, whose event makes the boss here (since fix-boss-intro-unmade-0143 it no longer plays the intro from the antechamber: below). The quest steps stay each game's own inside a dungeon (`CoopQuests`, coop_hook.cpp), so the door still asks the appear setting after another game's. Same cause, also covered: a player back from a Game Over or a reload during the fight, a session joiner, a player who arrives after the intro, every event-appear boss (King Dodongo, Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Koume and Kotake). Not covered: Twinrova after the merge for a game that never had the sisters; Ganondorf and Ganon (no room, nobody is moved). Gohma (placed) is moved as before. Tests: `boss_test.cpp`, `boss_scenes_test.cpp` (row 361).
- **Gohma's Appear once a fight (fix-gohma-intro-twice-0152).** Her intro has two parts: the door's flow (`Dm_Deku_BossIn`) and her own ask, `InsideTheDekuTree_BossAppear` (about 21 s). A game counted as ready to own her after the first part, so the server took her from her owner in the middle of the second; the new owner played it again, and then the old owner's copy did too. Now a game that saw her in her wait before the fight is not ready until its own Appear was taken, or she left that wait or lost life (`Readiness`, `Director::AppearDue`), and once the Appear ended in a game, that game's copy of her cannot ask it again in the same fight. Out of the fight (a wipe, a walk out) it is due again; a boss that is ours is never refused. The server does not give her back to the game it just took her from while her new owner's game is in her Appear (at most `boss_finder_intro_us`, 30 s): that game reads ready first, and she went to and fro with a new Appear each time. Tests: `boss_test.cpp`, `boss_scenes_test.cpp`, `session_test.cpp`.
- **Gohma's drop is owed to the fight (fix-gohma-no-drop-0152).** Correction of the line above: `Dm_Deku_BossIn` is the drop itself (what `InsideTheDekuTree_BossAppear` plays), the door's part is the room's `ShutIn` event. A joiner in her room is never asked that flow by name (its own door's `ShutIn` plays it, and is not skipped: fix-gohma-second-in-0152), the starter no longer claims her, and her owner's game asks the Appear itself when she is out of her wait, unhurt, with none taken (`Director::AppearOwedOurs`). See boss-multiplayer.md.
- **A beaten boss's room is no fight (fix-gohma-guest-pulled-0152).** With a save where the boss is beaten, the game's short start event after a load was taken for the intro (the Deku Tree's saved shut-in flag still reads set), and the others were put back in the room for up to 90 s. Now each game reads the boss's quest (`CoopBossBeaten::BeatenInGame`): past the death, with no living boss read in this visit and nobody fighting there, the room is no fight, no intro and no pull (`Sync::NoFight`), for all eight rooms, host and guests. A living boss read later makes it a fight again. Every save load of our own, also Try Again and a kept one, also takes our Link out of the room he was in (`OwnLoads`), and the host's late `FLAG_RESET` keeps only a fight entered since its last load. Tests: `boss_test.cpp`.
- **No intro without the boss (fix-boss-intro-unmade-0143).** Row 361 gated only the move; another player's intro was still asked in every game of the area (`Director::Join`), also where our game had not made the boss. The flow asked alone (`Dm_*_BossIn`) makes no boss, but it sets the save's `HavePlayedEvent.<flow>`, and the Fire Temple's boss room logic (`FireTemple_Level_Room_26`: `HoldGameDataHavePlayedEvent(Dm_FireTemple_BossIn)` -> `Delete_EventRequestActor`; `Create_Boss` from `Enemy_DungeonBoss_Volvagia_BossAppear`, which only her appear setting sets) then deletes the asker of `SageOfFire_BossAppear` for good: walked in, that player stood in an arena with "intro played" and no Volvagia, in that save. Now, in the boss room's dungeon scene, an intro of an event-appear boss our walk does not read alive (`CoopBoss::MayMoveIn` false: unread, or read gone) is not asked; one chat line instead, "<starter> started the fight with <boss>: walk in through the boss door" (once per fight), and the log `<flow>: not played here: our game has not made the boss ...`. A boss our game has made plays the intro as before; Gohma (placed), the boss rush stages, Twinrova's merge, Ganondorf and Ganon (no room) as before. Other games' player numbers, forms and local co-op seats change nothing here (one Director per game, the game's own walk).
  - **Appear settings (`intro_asks`).** Every event-appear boss's room asker setting, read from RSDB EventSetting and its flow (each sets the boss's appear state, makes the boss, then plays its `Dm_*_BossIn` by EventTransition): King Dodongo `Get_StoneOfFire_AppearBoss`, Phantom Ganon `ForestTemple_SageOfForest_PhantomGanonAppearance`, Volvagia `SageOfFire_BossAppear`, Morpha `Demo_SageOfWater_BossAppears`, Bongo Bongo `ShadowTemple_BossAppear`, Twinrova `SageOfSpirit_BossStart`. Our game's own ask of one is the fight's start in our game (a late walker's door: told as late, never a new fight for the others) and is never skipped (player report #30). Asked again in the same fight, with that boss still there since our intro ended, it is a replay and is refused at the event request, like a second death (fix-phantom-intro-replay-0152: Phantom Ganon's room asked his setting every 45 to 60 s in his second phase, and the replay was then taken for his death; why the room asks again is not known). Once his body is gone from our game (deleted alive counts: `CoopObjects::LastBossGone`) or our Link is out of his area for 1 s (a reload, a walk out) the next ask plays. The log says the first refusal of a fight once, with the seconds since the intro ended. Barinade's stays empty: Jabu-Jabu's boss shutter asks `Get_StoneOfWater_BossAppear` at every pass, and after the fight's start (`Get_StoneOfWater_IsAfter_Step13_01_Exp`) its flow only opens the door, so the name says no intro; her intro is still known by its flow and the older rules.
  - **The boss is made by our own event only (Phantom Ganon's intro).** Two players, the guest first through the door: at the title the host saw the horse with no rider, the guest saw both. In the host's log the boss and his painting riders were there before the host's own appear event began; in the guest's they came after it. Cause, from the code and the logs: `ForestTemple_SageOfForest_BossAppearance`, which the room reads to make him, was in the shared list (`coop_dungeon.cpp`), so the first player's flag made him in the second player's room too early. The same flag of King Dodongo and Volvagia (`Enemy_DungeonBoss_*_BossAppear`) was never shared; Twinrova's `SageOfSpirit_BossIn` is not either. Now it is each game's own. A save that got it from another player (set while the quest `SageOfForest` is still before Step08, the step his appear setting moves it to right after the flag) has it put back once per scene load, in a session, outside a boss room (`StaleBossFlags`). Not judged by `SageOfForest_IsBefore_Step08`: only his death setting clears that Bool (romfs `SageOfForest.bfevfl`), so in our own fight it is still 1; from Step08 on the room (`ForestTemple_Level_Room_22_Prefab_c724`) has no asker and makes him from the flag alone, so clearing it after a walk or a teleport out of the fight would leave the arena empty. And the area's intro move no longer moves a Link while an event of its own runs in the room of an event-appear boss: that event sets Link's place. Gohma (placed) is moved as before. **Not yet proven in a game**: rider, mask, lightning, green fog and the host's Link through the whole intro on the second player's screen. `InsideGanonCastle_IsBossAppearDemo` is still shared: its one reader is a placement in `InsideGanonCastle_Static`, a `BGM_Silence` area that is there once the flag is set (`Presence.FlagName`), so it makes no boss and starts no intro. Tests: `dungeon_test.cpp`, `boss_test.cpp`, `boss_scenes_test.cpp` ("Phantom Ganon's intro", "appear flag").
  - **Saves left so (the intro mend).** In a session, once per scene load with our Link in no boss room (`StaleBossFlags`, the issue 148 pass): `HavePlayedEvent.Dm_FireTemple_BossIn` set while `Enemy_DungeonBoss_Volvagia_BossAppear` is 0 and neither `HavePlayedEvent.SageOfFire_DefeatBoss` nor `HavePlayedEvent.Dm_FireTemple_BossOut` is set (never made, not beaten: the second is a copy's death played as the flow alone, whose beaten set waits for G2) is set back to 0, so room 26's asker is there again and the door makes her. Log `coop: boss: HavePlayedEvent.Dm_FireTemple_BossIn was set in this save with the boss never made here ...`. No other boss room reads its `Dm_*_BossIn` (every `Logic/*.ainb`; Gohma's room does, but she is placed), so no other boss is left without its asker by a played intro. Solo and co-op idle: not run.
  - **Our own fight's floor (issue 148 pass).** `DodongoCavern_BossGroundChange` and `FireTemple_BossGroundChange` are no longer cleared outside the boss room while the boss's own appear flag (`Enemy_DungeonBoss_Dodongo_BossAppear`, `Enemy_DungeonBoss_Volvagia_BossAppear`: set by the appear setting, back to 0 by the death, never shared) is set in our save: our own fight is on (a Game Over or a walk out mid-fight), and the room makes the boss from that flag. A stale one (appear flag 0, the boss's death not played here) is cleared as before. **Beaten: the floor stays (boss-guest-kill-end).** Both rooms make the blue warp and the heart container, and take the lava away, from this flag alone (`Create_WarpPrefab` and `Obj_Heart_Container_*` in `Logic/FireTemple_Level_Room_26_Prefab_80f5` and `Logic/Gimmick_DodongoCavern_BossBattle_75a7`). The beaten set did not hold it, so a player who missed the death got neither, and the mend cleared it for a player who left before taking them. Now it is in both sets, and the mend keeps it once the death is played.
  - Open: a late walker's own appear setting still plays in full (never skipped, report #30), though each appear flow makes the boss before its movie and has the game's own skip branch (`EventQueryIsEventSkipedMostRecent` -> `Get_StoneOfForest:BossAppearSkip_<boss>`). Tests: `boss_scenes_test.cpp`, `boss_test.cpp` ("fix-boss-intro-unmade-0143").
- **Boss doors (design-boss-door-entry-0142, phase 0: the table, no change in play).** Each boss room's entry door, read from the Banc files by `tools/puppet_pack/boss_doors.py` into `CoopLiveEvents::BossDoors()` (`coop_live_places.cpp` `kBossDoors`, kept apart from the shared `Places()`: a door entry is one game's own, never a `HavePlayedEvent`). The door is the placement nearest the boss placement (height counted twice) that is a door or shutter and names a ShutterEvent, NomralEvent or OpenChainShutterEvent. Tests: `live_events_test.cpp` ("boss doors: ..."), `test_puppet_pack.py` `BossDoorsTest`.

| # | Room | Door (Hash, place, game room, forward) | Door's events (Shutter / Nomral / OpenChainShutter) | Boss lock | Appear setting, asked by |
|---|---|---|---|---|---|
| 0 | Gohma | `Obj_SwitchShutter_A_01` 2271429267365535837, (-29.0, 53.0, 46.6), 10, +Z | - / `Common_Dungeon_OpenShutterMoveToPlusZ_Boss` / - | none | none (placed boss: no door entry) |
| 1 | King Dodongo | `Obj_DodongoCave_SwitchShutter_A_01` 16871561526373450485, (10.3, 92.4, -77.9), 19, -X | - / `..._Boss` / - | none | `Get_StoneOfFire_AppearBoss`, asker (24.0, 80.2, -77.1) |
| 2 | Barinade | `Obj_InsideJabu_Jabu_SwitchShutter_A_01` 8015922362823848795, (41.9, 104.1, -92.7), 16, -Z | `Get_StoneOfWater_BossAppear` both ways / - | none | the door itself |
| 3 | Phantom Ganon | `Obj_ForestTemple_SwitchShutter_A_04` 11429592239509371885, (0.0, 59.5, -40.9), 27, -Z | `..._Boss` both / `Common_Dungeon_OpenDoorChainLockMoveToPlusZ_Boss` | `Obj_DoorChainLock_A_02` 1742952115574306870 (Bool 0xc894dccf) | `ForestTemple_SageOfForest_PhantomGanonAppearance`, (-9.0, 80.9, -67.9) |
| 4 | Volvagia | `Obj_FireTemple_SwitchShutter_A_02` 7971893604208202501, (-39.0, 105.0, 0.0), 2, -X | `..._Boss` both / `..._ChainLock..._Boss` | `Dm_Obj_DoorChainLock_A_01` 16745846041661854430 (0x222ff0e0) | `SageOfFire_BossAppear`, (-64.8, 108.5, 0.1) |
| 5 | Morpha | `Obj_WaterTemple_SwitchShutter_A_04` 16702516366265541739, (-4.5, 131.4, -71.2), 23, -Z | `..._Boss` both / `..._ChainLock..._Boss` | `Obj_DoorChainLock_A_02` 8150285017328247978 (0x860d27e3) | `Demo_SageOfWater_BossAppears`, (-0.5, 139.5, -90.0) |
| 6 | Bongo Bongo | `Obj_ShadowTemple_SwitchShutter_A_01` 12557339757091997106, (-138.5, 42.0, 19.1), 22, +Z | `..._Boss` both / `..._ChainLock..._Boss` | `Obj_DoorChainLock_A_02` 2886468236376982865 (0x3f04ac16) | `ShadowTemple_BossAppear`, (-137.1, 10.7, 36.6) |
| 7 | Twinrova | `Obj_SpiritTemple_SwitchShutter_A_04` 8544696912463075599, (0.0, 135.0, -119.3), 33, -Z | `Common_Dungeon_OpenShutterMoveToPlusZ` / - / `Common_Dungeon_OpenDoorChainLockMoveToPlusZ` | none | `SageOfSpirit_BossStart`, (0.0, 155.5, -157.9) |

  What the table settles and what it leaves open (design section 2, N1-N4):
  - **N1 (read).** All 8 rows read from the romfs. Only Jabu-Jabu's door asks the appear setting itself; the other six event-appear rooms' doors ask the common walk-through event (`Common_Dungeon_OpenShutterMoveToPlusZ_Boss`) and the appear setting is asked by an `EventRequestActor` inside the room, so door entry there is: the door's own event walks Link in, then the room's asker makes the boss. Spirit's boss-key door (`Obj_SpiritTemple_SwitchShutter_A_03` 16853997340662105473, its chain event `SageOfSpirit_MiddleBossStart`) leads to room 32, 81 units from the Twinrova room: the room's own door is row 7 (no lock, plain door events).
  - **N3 (King Dodongo, open).** His door's event is the plain walk-through; his appear asker stands in his room below (y 80.2 vs the door's 92.4). Row 1's forward points away from the room's centre (-X, the room is +X): which side "through" is stays for the phase 2 owner check (King Dodongo last).
  - **N4 (read).** Each boss lock is `Obj_DoorChainLock_A_02` / `Dm_Obj_DoorChainLock_A_01` (AI `BossDoorChainLock.root`) and follows `IsChainLockDoorOpen.<door Hash>` (the Bool above, shared but for Ganondorf's, [dungeon.md](dungeon.md) locked doors): once the group opened it, our lock removes itself when its room loads. A lock still standing in our game = no door entry (design 4.4).
  - **Area (open, phase 1-2).** Every door is within the antechamber ring around its room (`kAnteGrow`), but by height Forest's door (59.5, band from 65) and Shadow's (42.0, band to 12) are outside the area: a Link waiting at those doors is not brought in today. Every appear asker is in its area.
  - **Finding the door actor.** The doors are named `Obj_<Dungeon>_SwitchShutter_*` (Deku's `Obj_SwitchShutter_A_01`): none has "Boss" in its name; phase 1 finds the door by its place (Translate) in the objects walk, and a Heroes vs Villains spirit tells it the same way (`CoopHvSpiritGame::BossRoomBehind`).
  - **N2** (the ask plays as "walk through", and which actor is the starter) is not decidable from the files: phase 1's probe or owner check.
- **Door entry is off (boss-door-2, 12-23): the player opens the boss door himself.** What the next two points describe runs only with `LICHII_COOP_BOSS_DOOR=1`. Read from the kept two-game logs: the walk-through event `Common_Dungeon_OpenShutterMoveToPlusZ_Boss`, asked by us, led Link away from the door in every logged run, with our Link as its starter and with the door as its starter through the door's own performer (Forest Temple: z -39.4 to -20.0, the door at -40.9; the same way at the Fire Temple's and King Dodongo's doors), and held him at the wall there for 20 to 83 s. The game's own ask, from the player's A at the door, led him from the same spot to -43.2 and ended after about 2.5 s. So the starter is not what sets the side; what the door hands its event besides its name is not known. Do not ask this event again without knowing it. Now, before the door of a boss our game has not made: no ask, no move, the line "walk in through the boss door" where a fight starts (only to a Link still before the door, `AtBossDoor`), and the game's own door and room make the boss. A late arrival past the door's plane is no longer stood back outside it during another game's intro. Tests: `boss_door_test.cpp`, `boss_scenes_test.cpp` ("boss-door-2").
- **Nobody is put into an arena whose boss his game has not made (boss-door-2, 12-23).** At a shared start a player in the area with no boss was put in the room and the boss's appear setting asked there. NEXT194, King Dodongo, guest first: the host's save had that event played (`HavePlayedEvent.<setting>`), so the requester dropped the ask and he stood in an empty arena; an earlier Phantom Ganon run dropped it the same way, and no logged run shows it working. The setting also moves the quest's step, so forcing the ask could set back a save that has beaten the boss. Now off (`Director::SetRoomAsk`, `LICHII_COOP_BOSS_ROOM_ASK=1` for a comparison): no move and no ask, the walk-in line instead; at the door his own game asks the setting itself. Not known: whether the game's own door makes the boss again in a save that has beaten it.
- **Door entry (design-boss-door-entry-0142, phase 1: Jabu-Jabu).** Where our game has not made the boss (`CoopBoss::MayMoveIn` says no) and the area's rules would move us in, a room in `CoopBossDoor::RowFor` (phase 1: Barinade's alone) takes our Link in through the door's own event instead of the walk-in line: he is put 1.5 m in front of the door (`StandFor`, 0.8 m sideways per player number), and once the door actor is on our actor list (found by its place, `NearestActor` within 1.5 m) and no event runs, the door's ShutterEvent (`Get_StoneOfWater_BossAppear`) is asked of our game through the live-event requester (`Requester::WantOwn`: our game alone, never dropped as played) with our Link as starter (`LICHII_COOP_BOSS_DOOR_STARTER=door`: the door actor; N2). A refused ask is asked again every 0.25 s, at most 10; never taken, no request seen in 8 s, the door not found, or taken with no boss made 60 s later: one line and the chat "walk in through the boss door" (once per fight). One log line per entry: `coop: boss door: <scene> asked <event> starter <link|door> -> taken|refused|walked in|timed out|...`. On: `LICHII_COOP_BOSS_DOOR=1`; else the walk-in line. Solo: no fight, nothing runs. Code: `coop_boss_door.h/.cpp`, `Director::DoorStep`; tests `boss_door_test.cpp`.
- **Door entry, phase 2: all rooms (build-boss-rooms-0144).** Every event-appear room takes the door entry (Gohma: placed, none). Jabu-Jabu's door asks the appear setting itself; the other six doors ask the common walk-through and the room's own asker makes the boss once Link is in. The stand is on the side away from the room's centre (King Dodongo's door faces out of its room: its forward is turned round, N3). The boss area's height band reaches the door's own height (Forest's door 59.5 below its room, Shadow's 42.0 above the pit), so a Link waiting at those doors is in the area. A boss lock still on in our game (`IsChainLockDoorOpen.<door>` false, N4) is never asked through: after 3 s `door locked here` and the walk-in line. Per room off: `LICHII_COOP_BOSS_DOOR_OFF=ForestTemple,ShadowTemple,...` (scene names) keeps the walk-in line there. Each room not yet seen in a game logs one `coop: boss door guess: ...` line per entry naming the line that confirms or overturns it.
- **Outside the area** (elsewhere in the dungeon or the world): no cutscene, no move, no black screen; one chat line, "<name> entered the boss room of <boss>", and later "<name> beat <boss>". This replaces the older dungeon-wide pull while the new rules are on (the cutscene-black follow-up: a far player was moved into the boss room by the matrix move).
- **Death.** The first game whose game takes the death event (`Dm_<Dungeon>_BossOut`) sends death started; every game in the area asks its game for it (a game whose own boss copy dies at the same time plays its own and starts nothing new). The heart container and the blue warp are what that event makes in each game; each player steps into the warp themselves. **Asked as the boss's own death setting (player report #88, guest-warp).** In the boss room's dungeon scene, a game whose object walk has the boss (`boss_ours` read: not a save that beat it already, whose Complete quest the Dodongo and Barinade steps would set back) asks its game for the boss's death *setting* (`outro_asks`: `InsideTheDekuTree_BossDie` = `Get_StoneOfForest` entry `Boss_Win`, `Get_StoneOfFire_DefeatBoss`, `Get_StoneOfWater_DestroyBoss`, ...), not the timeline `Dm_<Dungeon>_BossOut`. Read from the romfs: the blue warp is not the placement `WarpPoint_InsideTheDekuTree_01` (a model with no logic, shown by the timeline) but the module `Logic/Gimmick_Warp_FromDungeon` (an area that asks the warp's event when Link touches it), made by the boss's prefab graph (`Create_WarpPrefab` in `Enemy_DungeonBoss_Gohma_Prefab`, `_Dodongo_Set`, `_Barinade_Prefab`), which the room's logic drives from the quest (`InsideTheDekuTree_Level_Room_L_Common`: `Get_StoneOfForest_IsAfter_DefeatBoss_Exp`, `_IsAfter_GoToWarpPoint_Exp`). The setting's flow entry plays the timeline and moves the quest on in that game (`EventExecuteProgressChallengeStep`); the timeline alone moved nothing, and the shared quest step waits until Link is out of the dungeon, so in 0.11.1 a guest saw the warp but entering it did nothing. A refused setting falls back to the timeline once (`asking the death flow alone instead`). Not proven in game: that the live requester's ask of a `BossDie` setting plays with the guest's own copy boss, and that the room makes the warp from the step at once. Outside the area the dungeon's progress comes by the shared flags (the boss beaten, the medallion, [dungeon.md](dungeon.md)), with no cutscene.
- **One heart container for all.** A maximum life that rises in a beaten boss's area is that game's pickup: it sends a claim. The server takes the first claim of each boss and tells everyone (the claimer too); every game raises its maximum to that value once, inside or outside the area, late joiners by the shared `MaxLife` too. A second claim (the other side of a race) gets the same answer, and since games raise to the value and never past it, a race gives one heart, not two. A second pickup (the container still on that screen for a moment) never reaches the others: while in a beaten boss's area our own `MaxLife` may not rise past one container on our maximum when the boss died (or the answer, once known); the flag watcher puts such a rise back before it is sent (`FlagWatcher::cap_max`), so the max rule cannot pass it on. **Row 181 (0.11.7, Phantom Ganon):** player 2 took the container again after player 1's had raised everyone, and was stuck in the item get with the heart-increase sound repeating fast. Root cause: `MaxLife` has a live copy, Link's Life component (actor component +0x2b8), which writes its own max back into `MaxLife`. The cap put back only the flag, the component wrote the higher max back at once, the cap put it back again, and so on with no end (a put-back that worked reset its tries). The item get waited on the hearts, and the HUD played the heart increase on every pass. Now each put-back is a cap hold (`FlagWatcher::held_lower`), and the object walk lowers the component to it, as it does for the host's older save (rows 136/137, `LoweredMaxLife`). The game then keeps the capped value, and the hold ends after `kResetQuietFrames`. Every put-back counts; after `kMaxCapTries` in one hold the rise is left to the game, still never sent. The hold also ends when the group's own raise is written, when the cap rises past it (the server's answer) or goes (out of the area), at a load window's end and at the session's end. With co-op idle there is no watcher, so nothing is held. The server forgets the containers when the session empties. A boss beaten in this session: another game's new intro of it is not joined (a refight on another save plays alone). The container disappears from the others' screens by its shared placement key (`CoopDungeon::Keys`, `Obj_Heart_Container`).
- **Leaving and disconnects.** The starter leaving during the intro: nobody waits for it, each intro plays to its own end; if they left before ours began (the shared wait), ours still begins at its time. The player whose boss's death it was leaving during it: the fight is over in a game that has none of the death to play, once nobody is in the fight, so the next start is a new fight's. No end heard for 90 s: the fight is on. A winner who leaves right after its claim takes nothing from the others (the answer went out at once). Our own disconnect forgets every fight (a new session starts again).

| Boss | Intro / death events | Area |
|---|---|---|
| Queen Gohma, King Dodongo, Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova | `Dm_Deku_`, `Dm_DodongoCave_`, `Dm_InsideJabu_Jabu_`, `Dm_ForestTemple_`, `Dm_FireTemple_`, `Dm_WaterTemple_`, `Dm_ShadowTemple_`, `Dm_SpiritTemple_` + `BossIn` / `BossOut` | room + antechamber (the eight rooms above) |
| Ganondorf | `Dm_InsideGanonCastle_BossIn` / `_BossOut` | near the starter |
| Ganon | `Dm_FinalBattle_BossIn` (each game's own, not shared: "Late on the last field") / `_BossOut` (`Defeat_Ganon` is the ending's: not shared) | the whole field |
| Mini-bosses | none: no event flow of the RomFS is a mini-boss's intro or death | - |

Autotests: `tools/autotest/groups/hookshot-boss-cutscenes.txt` (`hs-boss-cutscenes-gohma`: intro with B before the door, then the death; `hs-boss-far-gohma`: B far, chat lines only; `hs-boss-cutscenes-dodongo`: both start together in the boss rush, then the death). **Not proven in game:** that a boss event asked by name plays right in a game whose own trigger did not fire (the boss copy's state, the door), that the antechamber margin fits the walls, that the game's container pickup raises `MaxLife` (the cap and the claim read it), and that the heart container vanishes live on the other screens.

## A non-owner's hits count (branch boss-hits, tracker 104, issue 150)

**Seen.** "Still only the player targeted by the boss can damage it" (a player report on 0.11.2). Two logs show why. In one player's own log as Gohma's owner (0.11.0, the same replay path as 0.11.2), 23 `DAMAGE` came in from the other players (`share got damage 1 for 0xd45e52e43b253151`). Every one was replayed (`replays a hit of 1`, 10 of them `where it landed in the hitter's game`) and none was taken (19 lines `a hit the boss's game did not take: its life stays its game's`, no hurt taken). So the hit place from boss-intro (above) is not enough: her game judges the template sword hit as no eye hit. In hs-boss-full 20261115-122137, B took her at 21 while A's was 17. The plain lower waited for a replay that never came (`its damage step has not seen our replayed hit yet: nothing given (life 21, owner's 17)`), and then A's copy was raised back to 21 as well. Each hand-over healed her, so only the player who kept her could wear her down.

**Now** (module only, `lichii/hook/coop_objects_sync.cpp`).
- The owner still replays another player's hit first, so her game reacts where it takes it. If her life is still above the target after the wait (`kHurtWaitUs`), the rest goes into our game's own Life step (`LifeWrite::direct`, patch 0007), never as a write. The hitter's game already judged that hit with its own damage rules on its copy: its copy's life fell there. Her game clamps the sum as it does any (Gohma keeps 1 outside her chance time) and runs its own death. Log: `a hit our boss's game did not take as a replay: N given to its own Life step (the hitter's game judged it)`, then `share hurt ...: N through the game's Life step`. The 5 s line counts them: `(boss hits to its Life step N)`.
- A boss copy that becomes ours with more life than its old owner's is lowered to the old owner's life through its own Life step (direct) instead of the plain lower. Log: `ours now with more life than its old owner's (21 > 17): lowered through its own Life step`.
- A copy is never given its owner's refused hit as a hit (the owner judges), and a copy is still held at 1 until the owner's death.
- Issue 403: after the wait, a boss copy (not dying) whose game refused its owner's stand-in hit gets its owner's life as a life through its own Life step (a plain life `LifeWrite`, not `direct`): no hit, no reaction, booked as given so it is never sent back as our hit, and its Life step still keeps it from dying. Before, a player who joined or rejoined mid fight kept a copy at full life all fight (Queen Gohma at 21 while the owner's was at 18): the owner's samples came with no new hit record, the one stand-in hit was refused, and `boss_stand_in_life` never asked again for that life. Log: `a hit the boss copy's game did not take: its owner's life N given to its own Life step`; the 5 s line counts it in `boss hits to its Life step`.
- Tests: `tests/lichii/objects_test.cpp` (boss-hits cases; the boss-intro case now expects the direct rest).

**The life a hand-over carries has every hit in it (branch fable-g2-bosses, rows 104/118, issue 150).** A boss changes owner on every stun by a non-owner, and the old `HANDOVER_STATE` carried the old owner's life as read, so any hit not yet in that number was given back to the boss at each hand-over. Five such hits, each now counted once:
- H1, the old owner's pending replay (`kHurtWaitUs`): it answers the ask with the life after it (`hurt_target`).
- H2, a `DAMAGE` the server passes on after the ask (the old owner reads it as a copy): `finish_handover` takes the hits passed on since the ask off the answer's life. The old cap (`hit_base - hit_sum`) stays as a minimum for older games.
- H3, the new owner's own hit summed but not sent yet (100 ms): taken off the life it is handed.
- H4, the new owner's own `DAMAGE` still on the wire (its epoch older than the change): the server gives it back to its sender (stat `damage_returned`), whose game takes it off within 2 s: a boss through its own Life step, an enemy by write.
- H5, a `DAMAGE` while the object has no owner yet (owner hold after a start): kept (16 at most, stat `damage_held`) and passed on to the owner when the hold ends, unless it is the owner's own.
A boss is never written, also at 0: a handed life of 0 (or one our own unsent hit ends) goes into its own Life step once (`death_given`), and its own game runs the death. Our hits on a copy are held back only until the owner news that follows a `HANDOVER_STATE`, not a fixed 2 s, so a boss handed on again at once keeps them. Logs: `ours now with a hit of ours not sent yet`, `our own hit crossed the hand-over`. Tests: `tests/server/session_test.cpp` and `tests/lichii/objects_test.cpp` (cases named "boss hand-over", H1-H5, D1). Not proven in game.

**The same at a session's end (H3 for `KeepBossLives`).** When the session ends (we left, the server dropped, the host's game crashed) each live boss copy takes its owner's last life so the fight goes on in our game; our own hit summed but not sent yet comes off that life first, as at a hand-over, or the end of the session gave it back. If it ends her there, the rest goes into her own Life step once (`death_given`, never a write) and her own game runs the death. Log: `the session ended with a hit of ours not sent yet`. A copy's own hit while a replay waits is ours, not the replay landing (the hit id rule, [objects.md](objects.md) "Whose fall it is"). Tests: `tests/lichii/objects_test.cpp` ("at the session's end our boss copy's hit not sent yet"). Not proven in game.

**Not proven in game.** That the Life step takes a direct sum on the owner's Gohma in a real fight. The test kill showed it does (21 -> 1). The check is boss-autotest round 5: the guest's eye hits show the owner's `given to its own Life step` line, and her life falls in both games.

## A copy's death runs in its own game (branch gohma-death, player report #105, 0.11.4)
Revirie's 0.11.2 host held a copy Gohma; the guest owned her. The host's game was asked her death setting
(`InsideTheDekuTree_BossDie`, guest-warp) while the copy rules still held her: Life at 1 (`HeldLifeStep`), the
owner's killing hit refused, her own brain and action changes skipped again after the event. Her death in the host's
game could never finish: a black screen, no fade back, no warp.
- **SetDying.** While the area rules' fight for the scene's boss is at outro or later (our death, or the owner's
  `outro_start`), the glue marks the room's bodies dying (`CoopBossNative::Table::SetDying`, `CoopObjects::
  SetDyingBosses` -> `Sync::SetDying`). A dying copy runs all its own changes (the ones skipped in the last frames
  are made late, once), its held Life slot is released, and its Life component is kept in `dying_life_` also after
  the owner's dead remove takes it off the owned list. `HeldLifeStep` turns any positive sum on a dying copy into its
  whole life (`max(sum, life)`): the next step ends it. A refused hit on a dying boss goes to its Life step after the
  wait, as for any enemy. The list empties on scenes off, a new fight and Reset. Log: `its death has begun: the copy's
  own Life step lets it die now`; totals `N ended in their death`.
- **A copy's life in step (fix-boss-life-late-parts-0152; unit tests, not seen in a game yet).** Players' v0.15.1 logs
  had copies off their owner's life for 2 to 88 s (`boss watch` lines, both ways). Four causes, for every boss:
  - *Its own life stop.* A boss's stop keeps its life at a phase's edge until its game has played that phase's move.
    Volvagia's is 20 of 60 (`MinLifeBeforeFallRock`): three logs show the copy at 20 with the owner at 14, 11 and 1. The
    owner's life for a copy (`LifeWrite::owner_life`) now passes the stops, as its death did. Below a stop the game's step
    records the crossing on its next frame and cuts that frame's sum to 0 (main+0x49ece4, never a raise).
  - *A combo.* Each hit started the wait for the replay anew, so nothing was given until 0.4 s after the last one. Now
    each hit has its own wait (`Object::hurt_steps`), also for other players' hits on our own boss.
  - *A give lost, or our own hit in the wait.* Nothing was given again for that life. Now the owner's newest life is
    given when the wait ends, and again every `kHurtLateUs` while ours is above it. The hit itself is never replayed again.
  - *Too low.* The copy took a hit of ours that the owner's game did not. After the answer's hold and `kLowLifeUs` it takes
    its owner's life back, as after a refill (else the owner's next hits did not show here).
- **The life stops (the Life-1 clamp, review-boss-0114 risk 2).** In hs-gohma-death 20261115-191432 the copy was
  released (`its death has begun`) and its own Life step was given her whole life (`21 given ... (its death has
  begun)`), but her game took her `21 -> 1` and held her at 1 against every `1 given` after it, while the owner's
  test kill took the owner's `21 -> 0`. The hold is the game's Life step itself (main+0x49d8c0, read from the game's
  code): after the frame's sum (main+0x49dcb0, LIFE_STEP) it tests `Life+0x70`, the count of the component's life
  stops, a ring at `Life+0x60` (0x14 bytes each: a share of the maximum life at +4, or with +4 NaN and +0xc set an
  absolute life at +8) that the actor's own code keeps. With stops, main+0x49ea94 cuts the sum so life stays at the
  first stop it would cross and records the crossing (`Life+0x1be8[Life+0x1be0++]`, until `+0x1be4` are recorded);
  bit 8 of `Life+0x1d18` takes nothing at all. The actor's code reads the crossings (Gohma: her death only in her
  chance time). A copy's stops are its own game's state of a fight its owner runs, so Gohma's copy kept a stop at 1
  that the owner's did not have. Fixed at that step: patch 0007's fifth hook (`HOS_COOP_WORLD_LIFE_STOPS`, after
  main+0x49dcbc, words checked) asks the module before the stop test, and a module answer of 1 clears w10, so that
  frame's sum goes past the stops as for a component with none. The module answers 1 only when the step takes the
  component to its death (`sum >= life`) and that death is its owner's (`CoopActorEvents::PassStops`): a copy boss
  whose death has begun or whose owner's died (`CoopBossNative::Table::Finishes`), or a judged give, the owner's life
  for any copy (CoopObjects' Lower: `LifeTable::Give(..., judged)`), so every enemy copy whose owner died dies here
  too, whatever its own stops. A hit our game judges (our own enemy, another player's hit on it) keeps every
  stop. The test script's `kill` is a kill: in the game that owns the enemy it goes past the
  stops too (`LifeWrite::test_kill`; LANE1 run 4 held a test kill at 1 outside her chance time); on a copy boss
  HeldLifeStep still holds it and the owner judges its hit. A real hit outside her chance time still stops at 1, as
  in a one-player game. Log: `the game's Life step asks the module before its life stops`, and the actors'
  10 s line counts `owners' deaths past a copy's own life stops N`. A game built before this hook keeps the stops:
  there a copy held by one still takes the death flow alone (below).
- **The revive (big-run-0115, boss-fails-0115).** The stops were not the only hold. In big-run-0115 every test kill
  went `21 -> 1`, also in the game that owned Gohma (hs-boss-fix-gohma-rev B: owner, `life stops 1` counted, `0 own
  Life steps held at 1`, life still 1). Read from the game's code: when the step takes life to 0 (main+0x49dd14
  `b.le` to main+0x49ed04) it asks a revive check, main+0x49d6b0 on `Life+0x18c0`: flags on the boss's BSA, then the
  actor's own callback (`[Life+0x18c0+0x240]`, its vtable +0x30), and adds what that answers back onto life. Gohma's
  answers 1 outside her chance time, so a death there ends at 1, as a one-player hit does. Past the stops is not past
  this. So the 11-15 copy held at 1 after its owner's death was most likely this too, and every boss with such a
  callback can do it (the copy's own state is not its owner's). Fixed beside the stops: patch 0007's sixth hook
  (`HOS_COOP_WORLD_LIFE_REVIVE`, after `add x0, x19, x8` at main+0x49ed0c, words checked) asks the module before the
  check; its 1 (only for the component whose stops LIFE_STOPS passed in that same step: an owner's death on its copy,
  or the test script's kill on our own) sets x0 = 0 and goes on at main+0x49dd18, where the step goes when the check
  answers 0. Every other death (a real hit outside chance time, anything our game judges) keeps its revive. Log: `the game's
  Life step asks the module before its revive`, and the 10 s line's `past its revive N`. Needs a game build with the
  new patch 0007; not proven in game yet.
- **Which bosses the revive holds (read in the boss files, 0.15.0).** The flags on the boss's BSA are the keys listed in
  `HealParameters`, `EnableGutsBlackboardKeys`: one key, `DungeonBossCommon_IsEnableGuts`, true from the start; besides
  a few moves of Gohma, Morpha, Volvagia and Ganon only the chance-time modules write it. Any key on answers 1. Listed
  for Gohma, King Dodongo, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova, Ganondorf and Ganon (both halves); not
  for Barinade, Kotake, Koume or the mini-bosses, which die from any killing hit. So a non-owner's killing hit that
  reaches the owner's game outside the chance time leaves such a boss at 1, as a one-player hit does; the fight goes on
  and any player's hit in the next chance time ends it.
- **The revive is asked on every step at 0 (boss-die-0116).** The skip above held for one frame only. LANE2
  2026-11-19 (module 861e61fe, hs-boss-away-reset and two more): the test kill went past the stops and the revive
  (`past a copy's own life stops 1, past its revive 1`), yet Gohma read `21 -> 1` and stayed in `Die` at life 1, no
  `Dm_Deku_BossOut`. The step's `b.le` at main+0x49dd14 sends EVERY step that ends at life 0 to the revive check, not
  only the step that took the life, and the skip was armed for that one step (a thread_local set by LIFE_STOPS), so the
  next frame's step asked her callback again and it gave 1 back. Now a death kept past its revive is kept
  (`CoopActorEvents::KeptDeaths`, `SkipRevive`): every later step of that component at 0 skips the revive too, until a
  step reads it alive (a heal, or a new actor's Life component at that address). Same for every boss with a revive
  callback and for an owner's death on a copy (the same path). Log: the actors' 10 s line `past its revive N (later
  steps kept dead M)`. Not proven in game yet.
- **The owner's death finishes the copy (review-boss-0114, every boss).** Nothing used to give a released copy its
  death: the owner's killing hit reaches it as a replay before the outro_start, its game refuses it, and after the
  400 ms wait a boss copy is never written (bosses are never resent either). So a released copy stayed alive unless
  that replay was still in flight when SetDying landed. Now `Sync` gives a copy boss that is dying AND whose owner
  says it is dead (its dead remove, or its samples at life 0) its whole remaining life in its own Life step, once
  (direct, never a write; `HeldLifeStep` passes it): its own game kills it and runs its own death. Not for our own
  boss, and not while the owner's still lives. Log: `its owner's is dead and its death has begun here: its life N
  given to its own Life step`; the share line counts `dying copies finished N`. That step goes past the copy's own
  life stops (above).
- **The told death is the owner's word too (boss-guest-kill-end, every boss).** A guest struck Volvagia's last blow and
  got no heart container and no warp. The copy was held at life 1. Since a boss's life 0 counts only once it lasted
  500 ms (boss-zero-life-lasting), and a still boss is sampled once a second, the owner's word could come later than
  the 1.5 s the Director waits; the dead remove comes only after the owner's cutscene. So the death flow played alone.
  Now the owner's outro_start is enough: while the Director waits for our copy (`Director::CopyAwaited`), the copy gets
  its last life on the next share (`Sync::SetDying`'s `told`), reads dead, and the boss's own death setting is asked.
  Of Twinrova only the fused body is told: Koume and Kotake at life 0 are her merge, not her death.
- **The setting waits for the copy to read dead (boss-0113 fallback, boss-0114-a).** Another's death while our walk
  reads our copy alive (`boss_ours` false, `boss_alive` true) never asks the setting at once: its flow would wait for
  that copy's death. The copy is released and finished right after that tick (the glue runs SetDying after
  `Director::Tick`; the finish above on the next share), so the Director waits up to `kCopyWaitUs` (1.5 s) for the
  walk to read it dead (life 0), then asks the setting (`our copy of the boss died here: asking its own death`): the
  whole death, the quest step and the warp in our game. With the life stops passed (above) a released copy reads
  dead a few frames after the release, so the 1.5 s is a fault guard. Still alive then (a game built without
  LIFE_STOPS, or a copy off the walk): the death flow alone (the timeline, as 0.11.1: `... one death cutscene here,
  nothing asked again`), and that player's warp does nothing until their Link leaves the dungeon (#88). A copy
  deleted by its owner's dead remove (gone, not dead here) reads removed alive (row 114 below), so it never gets a
  setting that would wait for it. Our own game taking the death setting itself ends the wait.
- **One death cutscene per game (review-boss-0114 risk 3).** The first version asked the setting again when the copy
  died after the flow alone, so its death cutscene played a second time. That re-ask is gone, and nothing else may
  play it twice: once our game took a boss's death (the flow or a setting, ours or its own logic's: `death_played`),
  while our Link is in that boss's area and no event runs, the Director's `refuse_deaths` bit is set; the glue
  publishes it (`CoopBossScenes::RefusedDeaths`) and the game's event request wrap (patch 0005,
  `HOS_COOP_WRAP_EVENT_REQUEST`) refuses any ask of that boss's death flow or settings at the request
  (`RefuseAsk`: the function is not run and x0 is 0, the manager's own "not taken"; phase 1 still reports it).
  While an event runs nothing is refused by us: during its death the boss's own logic asks its setting every frame
  and the manager refuses those itself, as it always has (about 50 asks in hs-gohma-death 20261115-191432 B, all
  before its event ended). A refused late ask asks no flow either. Log: `our game asked it again, not taken
  (refused at the request once its event is over)`.
- Tests: `tests/lichii/boss_scenes_test.cpp` (report 88 case: the real order, a copy that dies after the release,
  one still alive past the wait (the flow alone, then nothing asked when it dies, its late ask refused), our
  game's own setting, leaving the area; the owner's own death refused only after its event), `boss_native_test.cpp`
  and `objects_test.cpp` (dying release, late changes, finish; the owner's death finishing a copy whose killing
  replay timed out before SetDying), `actor_events_test.cpp` (PassStops, judged gives).
- In game: scenario `hs-gohma-death` (LANE1; PASS lines in its header).

## Phantom Ganon with more than one player (player report row 114, boss-0114-a)
PiscesGamer97's 0.11.2 host log (player-logs/piscesgamer97-phantomganon-20261116): the fight "bugs out" with two
players, and the host's death left it "fully scuffed".
- **Root cause: a boss off the walk read as dead.** Phantom Ganon left the object walk at life 15 (the share's
  `moved 4050 ... left`). `BossAlive` read "no body there" as dead, so the host's Game Over (an event, boss "gone")
  was taken for his death: `boss beaten` and BOSS_STATE defeated went to everyone, and the host's own rules came
  back to a beaten room. Any other event while he was off the walk would do the same.
  Fixed where it starts: `CoopObjects::BossAliveKept` (used by `LastBossAlive`, so by every boss rule) reads a body
  off the walk by what is known of it, with no timer (review-boss-0114 risk 1 replaced the first 30 s window).
  A boss's death is the game's own life 0, read while its death runs (its event deletes it later). So: last read at
  life 0 is dead; last read with life left and no delete request since is away (the game takes live actors off its
  list, churn-b), alive; last read with life left and then deleted (the game's delete request, patch 0007, or our
  own remove of a copy) is removed alive: never a death, and it no longer keeps a boss of several bodies alive
  (Twinrova's sisters). A body never read this scene (a save that beat it) still reads dead. The readings are
  forgotten with the scene (another scene's bodies leave with it, not one delete at a time) and on a new session.
  The emulator has no delete requests: there a body off the walk with life left is away. So the Game Over rule
  (boss-gameover-b: an event while our Link is dead is the Game Over unless the boss reads gone) holds again:
  "gone" is now a real death.
- **"Alive" is not "made" (fix-copy-end-boss-made-0153).** In lane run NEXT2-206 a second entry into Morpha's room read
  the first entry's body, off the walk after a room change and never deleted, as "our game has made the boss". Link was
  moved in and the bare `Dm_WaterTemple_BossIn` played with no boss, then the room's own ask, which makes her, was
  refused as a replay. An entry now goes by `CoopObjects::BossMade`: a body on the walk, for every event-appear boss.
  So no bare intro plays and the room's ask goes through. The refusal of a replay also takes `BossAway` (alive, off the
  walk, not deleted, our Link in the room ever since), so Phantom Ganon in his paintings still gets no second intro, but only
  if a body was on the walk at some tick since the intro ended here (`Fight::made_since_intro`): an old body still asleep
  on the walk when another player starts the intro lets the bare intro play, and if it goes before the end, the room's
  ask must make the boss. Volvagia (by reading): her room does not ask again once the intro was played, but an old body
  of hers means her appear flag is still set (only her death clears it), and the room makes her from that flag. The death
  rules are unchanged.
- **The copies are let go when the session ends (same branch).** The Mover puts its last lists on the copies every game
  frame, and after a leave nobody handed in new ones: Morpha stood still for good. `Mover::EndWishes` empties them and
  `ReleaseOurs` lets every copy go, bosses and plain enemies, as a hand-over to us does.
- **His painting show follows him.** `Enemy_GhostPicturePerformer_PhantomGanon`, `_PhantomGanonHorse` and their
  `_Imitation` (the riders in the paintings, real and fake) were shared objects with their own owner: in the log
  they stayed with player 2 while the boss went to player 1, so a copy game's riders came from another game than
  its boss. They are now parts of his boss group (docs/objects.md, "Groups").
- **A boss that falls out of its room comes back (row 178).** In the Forest playtest Phantom Ganon fell ~3 km after a mid-rush hand-over (a player went down), and every copy followed him there: after the next hand-over nobody had him in the room (a soft-lock). Now our own boss that drops 40 m below where it was first seen (`CoopBossNative::Table::kFallBelowStart`) is put back at that place with the same set-matrix call the copies are placed with (`Table::TakeReturns`), and its AI chooses again (at most 3 times, `kMaxFallRechoices`). A boss copy (`IsBoss`: a group's root, not its parts or plain enemies) is not put where its owner's samples say once that is 40 m below its first place (`Sync::kBossFallBelowStartM`): it keeps its place in the room, so the next owner has the boss there. Its 'gone' log line says `left (a boss that fell out of its room, row 178 ...)`.
- **Not causes (checked):** `PhantomGanon_Bullet_Thunder_Sho(ckwave)` "refused at create" in a copy game: the copy
  of the owner's thunder ball makes its own shockwaves, and the owner's come as copies (one set, as for every
  enemy shot). The older rules' `moving in (try N)` / `could not move ... giving up` lines while the area rules
  are on are only logged: the glue drops that pull (the area rules move players).
- Tests: `objects_test.cpp` (off the walk: away, removed alive, died, never seen; Twinrova's removed sister; the
  painting show's group).
- Not proven in game: a two-player Phantom Ganon run (proposed scenario `hs-phantom-ganon` from the player's save).

## Beaten by the group (G2, player report #241)

D9 ([sync-coverage.md](sync-coverage.md)) stays: every game in the boss's area runs the boss's own death setting itself,
which sets that game's flags, quest step and warp as a solo kill does. A game that did not (its player was elsewhere,
or an old build without the life-stops hook) kept the boss alive while the shared heart container key was taken, so a
reload brought the fight back with no container to win (#241, row 52).

- **The record: proven deaths only** (review of 5d801cb9: a beaten set written on a guess would stay in an absent
  player's save for good). `CoopBossBeaten::ProvenDeath`, the same rule on the server: a `BOSS_SCENE` outro_start or
  outro_end (a game took the boss's death event itself, by name, a copy's game only once its owner died; every
  game whose own death event ended sends the end, bsc-scenes-ledger) in that boss's dungeon scene (not the boss rush); the server keeps the outro_starts and tells a
  joiner each as the same player's outro_end. In our own game also Sync's `beaten_here` (the walk read the boss
  gone). Never a `BOSS_ROOM` defeated:
  Sync sends it from `Died` (proven) and from `GuessedOver` (an event in the fight with the boss not read, a long
  event with the boss hurt, an event that ended with the reading lost: Twinrova's merge, Phantom Ganon's paintings,
  Bongo Bongo, Morpha's grab), and it only ends the pull. Every game keeps the rooms for the session
  (`CoopBossBeaten::Record`); the server keeps the deaths and tells a player who joins later. Forgotten when the host loads a save (`CoopBoss::ForgetFights`, the server's `on_host_reset`: those bosses
  fight again, as the heart container claims, #52) and when the game leaves the session or the session empties.
- **The beaten set** (`lichii/hook/coop_boss_beaten.inc`, generated by `tools/puppet_pack/boss_beaten.py` from the
  romfs): what the boss's death setting writes in the dungeon (its flow walked with sub flows, not the dream world or
  the boss rush): the saved Bools it sets with their values, `HavePlayedEvent` of the setting, of its
  `Dm_<Dungeon>_BossOut` and of the intro `Dm_<Dungeon>_BossIn`, and the dungeon quest's step after its last boss step
  (RSDB Challenge `IsBossBattle`). Left out: unsaved flags (`PhantomGanonPaintings_TemporaryDelete`) and the fight's
  own state (`CoopDungeon::NotShared`, which the stale-flag mend clears). The rooms' own logic reads exactly these
  (`Logic/*_Level_Room_*`): Gohma's room makes the warp from `Gohma_DefeatBoss` and takes Gohma out from the shared quest (`Get_StoneOfForest_IsAfter_DefeatBoss_Exp`), not from that Bool; `Get_StoneOfForest_IsAfter_GoToWarpPoint_Exp` is read too;
  Dodongo's `HavePlayedEvent.Dm_DodongoCave_BossOut`, `Enemy_DungeonBoss_Dodongo_BossAppear` and `DodongoCavern_BossGroundChange` (warp, heart container, lava); Volvagia's `FireTemple_BossGroundChange` (the same three),
  `Enemy_DungeonBoss_Volvagia_BossAppear`, `HavePlayedEvent.Dm_FireTemple_BossIn` and `SageOfFire_IsAfter_DefeatBoss_Exp`;
  the other five their quest's `IsAfter_<step>_Exp`.

  | Boss | Quest -> step | Bools |
  |---|---|---|
  | Queen Gohma | Get_StoneOfForest -> GoToWarpPoint | Gohma_DefeatBoss |
  | King Dodongo | Get_StoneOfFire -> EscapeDungeon | DodongoCavern_BossGroundChange, Enemy_DungeonBoss_Dodongo_BossAppear = 0 |
  | Barinade | Get_StoneOfWater -> Step14 | |
  | Phantom Ganon | SageOfForest -> Step09 | SageOfForest_IsBefore_Step08 = 0 |
  | Volvagia | SageOfFire -> GoToWarpPoint | FireTemple_BossGroundChange, Volvagia_TemporaryDelete, Enemy_DungeonBoss_Volvagia_BossAppear = 0 |
  | Morpha | SageOfWater -> Step08 | Morpha_DeleteWater |
  | Bongo Bongo | SageOfShadow -> GoToWarpPoint | |
  | Twinrova | SageOfSpirit -> Step10 | |
  | Ganondorf (8) | Defeat_Ganon -> Step06 | |
  | Ganon (9) | Defeat_Ganon -> Complete | FinalBattleField_DefeatGanonStart; `HavePlayedEvent` of the sage, ending and credits events it plays |

  Every row also has the three `HavePlayedEvent` flags (the setting, BossIn, BossOut).
- **Before the appearance** (the before-boss presets, `tools/playtest/data/presets`; fix-party-wait-boss-room-0151).
  Each event-appear boss's appearance setting moves its quest INTO the boss step (its flow's
  `EventExecuteProgressChallengeStep`, romfs RSDB EventSetting) and sets its own Bools; a room whose quest already
  reads that step has had its appearance: the room's asker is gone and no fight starts (owner 12-20, Phantom Ganon at
  Step08). A boss "alive and not met" is the step just before, with the appearance's Bools at their before values:

  | Boss | Appearance | Moves the quest to | Before it | Its Bools (before) |
  |---|---|---|---|---|
  | Queen Gohma | InsideTheDekuTree_BossAppear | Get_StoneOfForest DefeatBoss | MeetBoss (her door trap sets GoToBossRoom, A256) | Gohma_IsLightingForBattle = 0 |
  | King Dodongo | Get_StoneOfFire_AppearBoss | Get_StoneOfFire BossBattle | DungeonStart | Enemy_DungeonBoss_Dodongo_BossAppear = 0 |
  | Barinade | Get_StoneOfWater_BossAppear | Get_StoneOfWater Step13_01 | Step13 | Barrinade_ChageEnvPallet = 0 |
  | Phantom Ganon | ForestTemple_SageOfForest_PhantomGanonAppearance | SageOfForest Step08 | Step06_2 (an area in the room sets Step07, A256) | ForestTemple_SageOfForest_BossAppearance = 0, SageOfForest_IsBefore_Step08 = 1 |
  | Volvagia | SageOfFire_BossAppear | (no step: room 26's logic moves MeetBoss -> DefeatBoss as Link walks in; DefeatBoss arms the NoEscape box, row 1949, before he is made: a respawn there stays in place, `CoopQuests::FightBoxes`) | SageOfFire MeetBoss | Enemy_DungeonBoss_Volvagia_BossAppear = 0 |
  | Morpha | Demo_SageOfWater_BossAppears | SageOfWater Step07_2 | Step07_1_Safety (arms the room's NoEscape box already: `CoopQuests::FightBoxes`) | |
  | Bongo Bongo | ShadowTemple_BossAppear | SageOfShadow DefeatBoss | BeforeBossRoom | ShadowTemple_Level_StartBossBattle = 0 |
  | Twinrova | SageOfSpirit_BossStart | SageOfSpirit Step09_01 | Step09 | SageOfSpirit_BossIn = 0 |
- **Ganondorf and Ganon** (bosses-next-a-2, 2026-11-17). Root: the record, the proof and the "never in its own scene"
  rule all went through `CoopBoss::Rooms()`, which has the eight dungeon rooms only, so the final fights were never
  kept and `Defeat_Ganon` (each game's own: `coop_quests.cpp` leaves the final battle out) stayed where it was for a
  player who was not there. Now each set has its boss index (BOSS_SCENE's: 8 Ganondorf, 9 Ganon), a death scene
  (`CoopBossBeaten::DeathScene`: `InsideGanonCastle`, Room_26's `Create_Ganondorf`; `FinalBattleField`, the Banc in
  `Banc/GanonCastle/`; never their boss rush `GanondorfStage`/`GanonStage`) and the scenes it is never given in
  (`KeptScene`: for both the whole end sequence, `InsideGanonCastle`, `CrumblingGanonCastle`, `FinalBattleField`).
  Ganondorf's death moves `Defeat_Ganon` to Step06 (after the boss step Step05), Ganon's to Complete (after Step09);
  both set: one write, the furthest step, in whatever order the record holds them. `EscapeFromCrumblingGanonCastle`
  is read only by `CrumblingGanonCastle`'s own logic, so neither set gives it. Check in game: a player away from the
  final fight gets Step06 (then Complete) at the next load outside the castle; a Step06 save entering
  `InsideGanonCastle` finds no Ganondorf (Room_26 creates him only up to Step05) and gets on as a save made during
  the escape does.
- **Inside the end sequence: followed, not only given** (`coop_end_stage.h`, design-final-castle-escape-0152). The
  castle, the escape and the last field are each entered only by one game's own event, so a player who was not in it
  was left behind. Now, on a free frame, that game asks the event's own scene change with its own arrival event:

  | Our Link stands in | What the party has proven | Goes to | Arrival event (`Defeat_Ganon:`) |
  |---|---|---|---|
  | `InsideGanonCastle` | Ganondorf dead (the record, boss 8) | `CrumblingGanonCastle`, `CrumblingGanonCastle_StartPos` | `CrumblingGanonCastle_Arrive` |
  | `CrumblingGanonCastle`, or `InsideGanonCastle` with Ganondorf dead | another player stands on `FinalBattleField` | `FinalBattleField`, `FinalBattleField_Entrance` | `InsideGanonCaslte_Dungeon_Escape` (sets Step07 and the restart point) |

  **What the last gate's own event leaves (fix-final-follow-escape-complete-0152).** The gate is an entrance actor
  that first plays `EscapeFromCrumblingGanonCastle:CrumblingGanonCastle_EscapeComplete`, the only setter of the
  escape's quest to Complete, and only then changes the scene; the follow skips it. Each step of the escape's run
  (Reset, Step01..Step13) names `Npc_Hylia_Zelda_Adult` as participant with an escape schedule, and Ganon's
  appearance waits for the field's Zelda (`EventAIScheduleWarpToAnchor`). So a game that stands on the last field in
  the story's end with that quest still at a step of its run gets Complete: the GameData step, and the manager's
  entry through the game's own `ChallengeMgr::setStep` (what an NPC's schedule follows), in events too, on every
  quest list while it stands there (a reload of the last battle's restart save is put right again). Ready (straight
  from the castle), NotReady and Complete are left alone. Log: `coop: end stage: quest EscapeFromCrumblingGanonCastle
  ... -> Complete` and `coop: story: quest EscapeFromCrumblingGanonCastle ... asked of the game's ChallengeMgr`.
  From the castle, Ganondorf's set above is given with the ask. Never alone, in a race, a Trial of Courage run or a
  Heroes vs Villains round, nor once Ganon is dead. The proof for the last field is the other player's scene, not
  Ganon's intro: the server keeps no intro for a player who joins later or restarts the escape after a game over.
  A game whose own last gate is just done waits 2 s first, and an ask still held when our Link leaves the scene is
  dropped, so the field is never loaded twice. A party member stands on the last field only while their game is not
  loading (`CoopEndStage::OnField`, the teleport list's reading): the last sample of a game that goes to the title or
  restarts still names the field. On the title a game says loading for as long as it stays there (`Sampler::frame`,
  the title stay), so the others are not drawn to a field that player has quit.
- **Late on the last field** (audit-final-fight-late-arrival-0153; romfs 1.1.1 read, not seen in a game).
  `FinalBattleField`'s logic (`FinalBattleField_Prefab_fc9f`, `Enemy_DungeonBoss_Ganon_Prefab_4524`) reads only that
  game's own `Defeat_Ganon` step and `HavePlayedEvent.Dm_FinalBattle_0010`. Its asker (`EventRequestActor`, our Link in
  the middle area) asks `InsideGanonCastle_Dungeon_BossAppear_2`, which moves the quest to Step08, makes
  `Enemy_DungeonBoss_Ganon` and plays `Dm_FinalBattle_BossIn` as a sub-event. `coop_boss_scenes` knows the flow's name
  only, and the request names the setting, so Ganon's intro is in no game shared, held or skipped (two players' logs:
  the setting taken once in each, no intro line): every game starts its own Ganon when its Link walks in, the first
  one's is the owner's, a later one's a copy. A player who comes late (a follower, a game over's restart at
  `RestartPos_Ganondorf_BossBattle`, a joiner) plays the arrival scene and the intro alone and joins the first half.
- **Given one way, outside the boss's scene, only at a scene load.** The bosses the record holds when a scene is
  first seen are given there, once, while our Link stands in any scene but the boss's dungeon. A boss beaten while we
  stand in a scene waits for the next load (a door, a warp, a reload), never mid-scene: some of the set is read live
  outside the dungeon (`Gohma_DefeatBoss` by Kokiri Forest's `Npc_Kokiri_011`, `HavePlayedEvent.Dm_DodongoCave_BossOut`
  by Death Mountain Trail's `DeathMountainTrail_Child_Prefab_6f34`, `SageOfForest_IsBefore_Step08` by Kokiri Forest's
  `Level_All_01` and `Level_Area_01`; romfs `Logic`), and in the game alone a kill is always in another scene, so those
  scenes never see them change while loaded (review of c78d17c4, boss-away-crash). Then each Bool not at its beaten value is written to it, and the quest
  is raised to the step only from a step before it: a save that finished the dungeon (Complete) is never stepped
  back. Never in the boss's own dungeon scene: its room's logic is loaded there (maybe a fight); the next scene gives
  it. The dungeon then loads as a beaten save's: no boss, the blue warp there; a reload of an older save of ours gets
  it again at the next scene. Log: `coop: boss: <boss> was beaten by the group, not in this game: <flag> ...`.
- **In the boss's own dungeon: live** (rows 136/137, boss-away-0115). Read from the romfs (`Logic/InsideTheDekuTree_Level_Room_L_Common_865f`, its links): Gohma's room makes the blue warp from `Gohma_DefeatBoss` alone (`Create_WarpPrefab`, held live), deletes Gohma from `Get_StoneOfForest_IsAfter_DefeatBoss_Exp` (the shared quest) and shows the container while the shared `InsideTheDekuTree_Heart_Container_Obtained` is 0 (the room sets it when it is taken). A player still in the Deku Tree at the kill had the quest moved by the group (no Gohma) but no `Gohma_DefeatBoss` (no warp) and the set was kept out of the whole dungeon scene: a pit with no boss, no warp and no way out, and a reload into the dungeon never gave it (#136). Now, in a dungeon boss's own scene (0 to 7), `Apply` gives the set as soon as the record has it and our Link is out of that boss's area (`CoopBossScenes::InArea`; in it D9 plays the boss's own death). Other scenes still wait for their next load (47b2bd06), and Ganondorf's and Ganon's end sequence is unchanged (no room; the escape reads Defeat_Ganon live).
- **In the boss's area, once no death of ours can run there** (row 136, boss-warp-136). D9 asks the boss's death only of a game that is in the area when the death starts. A game that came into the area afterwards (walked in during the others' death cutscene, fell into Gohma's room later, joined the session there, Game Over or a load into the room) or whose ask was refused (the death flow alone: no quest step, no warp) had nothing left to run it, and the set waited for a walk out of a room whose only way out is the warp. Now `Apply` waits in the area only while `CoopBoss::DeathMayRun(boss)` (the Director: an outro_start not yet taken, a death waiting for its shared start (our held ask, or our join of another's), our ask within kJoinUs, its event playing, the wait for our copy to read dead) or any event runs in our game; then the set is given there, live, and the room's own logic makes the warp and shows the container (if nobody took it; the container's taken flag is shared, and everyone's maximum comes from the server's one BOSS_HEART answer, so no repeat). The shared start's wait has to count: the set holds the death's own `HavePlayedEvent`, so a set given in that wait made every game drop its ask of the death at the shared time as played already, and no ending ran (seen at Volvagia, two games). A host-reset put-back (row 138 (4)) follows the same rule since row 159 (below).
- **The host's older save** (row 138 item 4). The set's Bools are each game's own, so the host's FLAG_RESET never sets them back, while the shared quests (Get_StoneOfForest, Get_StoneOfFire, Get_StoneOfWater, SageOfForest, SageOfFire) go to the host's step. A guest that held the boss beaten then had the warp up while the quest said the boss was alive: the warp AND Gohma in one room. On `report.host_reset` `Apply::HostReset` marks those five bosses; at the next `Check` where a set would be given (out of the boss's area in its dungeon, anywhere else at once), when the quest reads a step in `below` and the record does not hold the boss again, each Bool the death raises goes back to false (not `..._BossIn`: a save from after the intro has it), and `<quest>_IsBefore_<Step>` goes back to true when the quest is before that step (SageOfForest_IsBefore_Step08). King Dodongo's `BossAppear` (cleared by the death, no rule for its value before) is left. Row 159 (0.11.6, Gohma): the host beat her with the guests and loaded its save from before the fight, before anyone took the warp. Its FLAG_RESET put the shared quest back at once, and her room's logic, which reads it live (`Delete_Gohma`), showed her again in every guest's game, while the put-back waited for the guests to walk out of a room whose only way out is the warp: the guests had the warp AND Gohma, the host neither warp nor kill. Now the put-back in the boss's area waits only while a death of ours may run there (`death_here`, as the set itself, row 136); then the Bools go back in the room too (the room's logic holds `Create_WarpPrefab` live: the warp goes), so every game fights the boss again as the host's save has it. A host save that kept the kill (quest past the boss step) or a boss proven dead again since the reset leaves every game beaten (the record gives the set, the host included). The heart container follows: its taken flag and everyone's maximum come back from the host's save (FLAG_RESET, the reset hold), the server forgets the claims.
  **Bosses whose quest is each game's own** (row 159, B #38: Morpha SageOfWater, Bongo Bongo SageOfShadow, Twinrova SageOfSpirit, Ganondorf and Ganon Defeat_Ganon; every boss with `LICHII_COOP_QUESTS=0`). The host's FLAG_RESET never sets their quest, so a guest's game kept the kill while the host fought again. Their rooms make the boss, the warp and the container from that quest (romfs Logic `WaterTemple_Level_Room_23_Prefab_eb85`: `Create_Morpha`/`Delete_Morpha`, `Create_WarpPrefab` from `SageOfWater_IsAfter_Step07_1/07_2_Exp`; `ShadowTemple_Level_Room_B3FB4F_Q_Prefab_f38f`: `Cerate_Boss`/`Delete_Boss`, `Create_WarpPrefab` from `SageOfShadow_IsAfter_MeetBoss/DefeatBoss/GoToWarpPoint_Exp`; `SpiritTemple_Level_Room_34_Prefab_90de`: `Cerate_Boss_00/01`, `Create_WarpPrefab` from `SageOfSpirit_IsAfter_Step09/09_01/Step10_Exp`; each has `Obj_Heart_Container_*`, a placement pickup whose taken key is shared and went back to 0 with the host's save): a guest's beaten room could show a second container (a repeat). Now, after its own save load (not Try Again), the host sends `BOSS_ALIVE` ([protocol.md](protocol.md), "Boss cutscenes"): which bosses its save holds alive. A guest takes those that died this session (its record's `SeenMask`, kept over a host reset; a boss its own save beat before the session stays its own) off its record and, at the next Check where a put-back may run (as above; Ganondorf and Ganon never in their end sequence), when its quest holds the boss just beaten (the death's step, or a later one up to the quest's last boss: Defeat_Ganon Step06 to Complete for Ganondorf), writes the quest back to the fight's step (`below`'s last) and the Bools as above: no warp, no container, the boss again, as on the host. Ganondorf and Ganon both alive: one write, the earlier step. A quest that went on past the boss (the guest took the warp on: the sage, the next dungeon) is left as that game's own. Log: `coop: boss: our save holds bosses ... alive` (host), `the host's save holds bosses ... alive` and `<boss> is alive in the host's save: <quest> -> the step before its death` (guest). Quests each game keeps (SageOfWater, SageOfShadow, SageOfSpirit, Defeat_Ganon) are not reset by the host, so the guest's boss stays as its own save has it, quest and Bools together. The host's own load and solo / co-op idle write nothing.
- **The heart container.** Its placement key is shared (taken), and the game that took it raised everyone's maximum
  (BOSS_HEART). With the set given, an absent player never meets a refight whose container is already gone.
- Solo or co-op idle: nothing is recorded, nothing written.
- Tests: `tests/lichii/boss_beaten_test.cpp` (the table against CoopQuests and NotShared; ProvenDeath; the record;
  once per scene load; never in the boss's scene; Complete kept; unread flags kept), `boss_test.cpp` (a heuristic
  Defeat never reaches the record), `tests/server/session_test.cpp` (a later joiner is
  told; not after the host's save load; a new group starts with none), `tools/puppet_pack/tests/test_boss_beaten.py`.
- Not proven in game: B beats Gohma while A is outside the Deku Tree; A walks into the boss room: no boss, the warp
  works; A reloads: still beaten. Dodongo and Volvagia: an absent player's beaten room shows the floor, the warp and the heart container
  (`BossGroundChange` is in the set since boss-guest-kill-end). A player still inside the dungeon (not in the room) at the kill gets the set only
  once they leave its scene; until then, as before, nobody is pulled into that room again.

## Boss turns: every player fights the boss (2026-11-21)
**Seen.** In two-player runs and a player's report, Phantom Ganon went for one player the whole fight, and only that
player played his ball rally. The boss's AI runs in its owner's game alone, and it fights that game's Link. Other
players' puppets are perceived (above), but a target sticks once chosen, and a puppet has no body: the ball passes
through it in the owner's game, and in the puppet's own game the ball is a copy that its sword cannot send back.

**What changed (server, `Session::next_turn`).** A boss in its fight takes turns. Once one owner has had it for
`boss_turn_us` (20 s, from the fight's start or the last change of owner), the server asks it over to the next player
by player number, round and round (1, 2, 3, 4, 1 ...). That player's game then runs the boss, and its AI goes for
that player's Link: the ball rally, the charges and the breath are played with each player in turn, with the real
hit and reflection in that player's own game. The turn goes only to a player whose game has it loaded, has played its
intro (`unready` is not set), is up and playing (not paused, downed, dead or in an event) and stands within
`boss_turn_m` (40 m) of it. It waits for a calm moment: no hit passed on for `boss_turn_quiet_us` (3 s), the owner not
hitting it (`boss_owner_hit_hold_us`), its life above 0, and its owner's animation no death and no cutscene. A shot of
the owner's game still in the air does not hold it (2026-11-21: that hold, `boss_turn_shot_us`, met the attack-end
edge right after every shooting attack, and Phantom Ganon got no turn at all in the proof run); his rally ball is a
split shot, each game's own ([boss-multiplayer.md](boss-multiplayer.md)). A hand-over carries the boss's state as
every other one does (native boss sync, the life with every hit in it). `boss_turn_us` 0 turns it off. Counted in
the server's `enemies:` line as `boss turns`.

**Only at the end of the boss's own attack (boss-turns-0119, the gates from boss-0119).** Geno's rule above is the
one turn rule; it now also waits for the boss's own attack edge, read in the owner's game:
- *The attack, the game's own.* The owner's walk reads the attributes of the boss's five action slots' verbs from its
  BSA, as the game's own "has action verb attribute" method does (main+0x507be0: verbs at BSA +0x54, the verb table at
  +0x1a40, 16-byte entries, 282 verbs, bits at +8). Attack is attribute bit 0, Interrupt (the reaction moves that cut
  a move) bit 1, in all 33 ActionVerbAttributesSettings of the bosses, mid-bosses, Iron Knuckles, Dead Hand and the
  shooters (checked offline in boss-target-0118: Attack on 23 verbs, Interrupt on 47, no mismatch). Each sample of a
  boss carries `object_state::attack_read`, and `attacking` while its attack sequence runs ([protocol.md](protocol.md)).
- *A reaction never ends a turn (`addr::InAttackSequence`, per actor).* After an Interrupt the sequence stays on until
  the boss's own next attack, and falls where that attack ends. Phantom Ganon's SmallDamage (verb 134) runs on into
  'Run' (verb 40, no attribute), the reaction's tail: handed over there, the new owner's game started Run over and
  nothing ended it (lane runs 20261120-180245, -184021).
- *The server (`Session::note_attack`, `next_turn`).* The turn passes only within `boss_turn_edge_us` (1 s) of the
  owner's sample where the bit fell, after the 20 s and with every calm rule above, and never in a stun animation
  (`anim::IsStun`: Stun, Down, Fall, Faint). An edge missed for a hit waits for the next attack's end. An edge is read
  only within one owner's epoch: the old owner's last "attacking" is never the new owner's end. An owner whose samples
  never say `attack_read` (an older build) keeps its boss, so a boss is never handed over blind. Nor is a turn given TO
  an older build: a game takes turns only when its presence lists the boss with `object_presence::takes_turns`
  (boss-turns-older-0119), else it would keep the boss for the rest of the fight; the next game by number gets it. A phase with no
  attack (Phantom Ganon in his paintings, Gohma on the ceiling, Volvagia burrowed) never gives a turn.
- *A rally ball holds the attack (row 211, shot-reflect-211-4; `CoopObjects::AttackWithRally`,
  `CoopEnemyShots::IsRallyBall`).* Ganondorf's light ball leaves during BasicAttack (verb 112), and the verb falls into
  103 (no attribute) while the ball still flies at the player: an attack end by the read above. In the proof run
  20261123-031042 (B owner) each of the three turns passed there, ball in the air: B sent the ball back, his own Ganon
  began his volley ('Parry_Ready'), but B's game had just become a copy and A's verbs (no ball in A's game) took it
  over; no rally ever reached a stun. The ball and his answer to it (the volley, or the stun of a rally won) are one
  attack. So the owner's walk keeps the boss's `attacking` on while a rally ball of its own (a boss ball a sword sends
  back: Ganondorf's `_Bullet_LightBall` and `_Bullet_ChargeLightBall`, Phantom Ganon's `_Bullet_LightBall`) is in
  that walk's actor list (read in `Collect` and handed to the sync, `Sync::SetRallyMakers`: a shot is no shared
  object, so it is never in the walk's shared list; the first build read that list and the hold never came on, run
  20261123-045939, where no turn came only because the other player was still loading), and the edge comes when the ball is gone (it hit a Link or a wall; sent back into him it ends in his
  stun, which holds the turn anyway). Logged once a hold: `<boss>: its own rally ball flies here: its attack goes on,
  no boss turn (row 211)`. Every other boss shot checked (the kShots / kSplit tables): their makers never answer
  them (Phantom Ganon's bolt and shockwaves, Ganondorf's shockwave, thunder and spread, Ganon's shots, King Dodongo's
  fire, Volvagia's rocks, the Moblin club wave, Flare Dancer fire), so a hand-over mid-flight changes nothing: each
  game keeps its own shot (split) or the shot stays with the game that made it, and they keep the no-hold rule
  above. Twinrova's beams (sent back by the Mirror Shield) belong to a battle-manager group, which takes no turns (row
  222). Bongo Bongo, Barinade, Morpha, Gohma and Dark Link fire no shot that outlives an attack.
- *The copy takes the owner's first move after a hand-over (row 211, `Table::Step`).* At a hand-over's first frame
  the copy's own AI has already asked its action slot (its own requests are skipped only once the owner's verbs
  came), so the owner's first move answered 3 (the slot took a request this frame) and was dropped: Ganondorf's
  copy played BasicAttack's animation without its node, so the copy never fired its own (split) ball, and each game
  saw only the balls of its own turns (2 per game in ~5 min). A busy answer with none of our moves taken for that
  boss this frame is now asked again next frame (at most `Table::kBusyAsks`, 3); a busy one after ours was taken
  this frame (the owner's second ask in a frame, which its own game answered the same) and every other refusal are
  still not asked again (row 190). Generic: every boss and every brain-path enemy copy. Counted in the
  `bosses: ours sent` line: `N answered a busy slot, M of them asked again next frame`.
- *The new owner goes on (`CoopBossNative::PlanMadeOurs`).* Handed over between moves, the copy's own brain asked the
  move its body runs: nothing is asked again, its AI goes on from that phase and move. Mid-move (a forced hand-over:
  owner downed or gone, a stun of the copy): an attack starts over (row 178); a move that is no attack (a walk, a
  turn, a reaction's tail) never does: its AI chooses again from its body (row 149's re-choice; row 325 below).
- *Every boss fights the Player only* while turns are on (`LICHII_COOP_BOSS_TURNS`, on unless "0";
  `Table::PlayerOnlyBoss`): a boss whose perception picked a puppet gets no attack permission, never attacks, so never
  reaches an attack end. Each game's boss fights its own Link; the turns bring it to each player.
- *The stall count goes on (`Table::Hold`)* through the re-choice's own short move, so a boss stuck after a forced
  hand-over reaches 3 re-choices and the server's stall rule frees its fight lock (row 149).
- Each turn is logged by the server: `boss turns: <actor> of player N: its attack ended: to player M (turn K)`.
- Every owner change of a boss (or a boss group's root) or a battle manager is logged by the server with the rule that made it
  (row 222 follow-up, review-01111-b): `hand-over: <actor> (group G) player N -> player M: <why>`, for example `its
  owner is unfit (dead 0 s)`, `its owner's game has not begun the fight (unready: intro or event)`, `a turn: its attack
  ended`, `a stun by a copy (issue 150)`, `the near rule ...`, `its owner let go of it ...`; ` (the owner did not
  answer)` is added when the change came without the owner's answer. In the first hs-twinrova-orders run (20261122-111320)
  the two unlogged hand-overs were read from the games' logs: A still in its intro event (unready) -> B; B dead
  (`DreamWorld_GameOver`) -> A. Both are those rules, not a bug.
- Solo or idle: no other fit player, no turn; the hook reads attacks only to send them.

**Every boss checked for the edge and for a phase change in a turn.** The edge is the generic read above (the same
two bits in every setting), so no boss needs a list of its own moves. A phase change comes from a hit (its reaction
is Interrupt, latched to the next attack's end, and the 3 s quiet), an event (event animation, busy owner) or a stun
(stun animation); each holds the turn. The phases with no attack (the list boss-target-0118 found) give no
turn at all. Read from the code and the earlier runs; only Phantom Ganon has had lane runs:
- Gohma (eggs, larvae follow her): ceiling wait, no attack: no turn. Before her fight: never stuck (row 189).
- King Dodongo (roll centre a part): his roll, no attack: no turn until an attack ends after it.
- Barinade (tentacles, jellyfish parts): the jellyfish phase, no attack: no turn.
- Phantom Ganon: inside his paintings, no attack: no turn; the ball rally (the shot rule too); SmallDamage's tail.
- Volvagia: burrowed, no attack: no turn.
- Morpha: in her water, no attack: no turn.
- Bongo Bongo (hands are parts, they follow the root): the hands' phase, no attack on the root: no turn.
- Twinrova (Koume, Kotake as parts): in the air, no attack: no turn; the merge is an event.
- Ganondorf: in the air, no attack: no turn; ball rally as Phantom Ganon's. No ready gate (no `CoopBoss::Room`).
- Ganon: no ready gate; never at life 0, in a death, an event or a stun animation.
- Mid-bosses (Dark Link, Iron Knuckle, Flare Dancer, Big Octo, Lizalfos, Gerudo Thief, Poe sisters, Dead Hand): the
  same read (Dark Link has 286 verbs: his top 4 read entry 0, as the game itself does).

**Tests.** `tests/server/session_test.cpp`: "boss turns" (three players, round by number; a calm moment, near, up and
ready; a shot in the air does not hold it; each at an attack's end), "boss-turns-0119" (no turn in a phase with no attack, waits for
the attack's end, a stale edge, no attack read, a stun, the old owner's attack). `tests/lichii/boss_native_test.cpp`
(the attribute word, the attack sequence after a reaction, PlanMadeOurs, the stall count), `objects_test.cpp` (the
sample bits).

**Not proven in game.** That every boss's AI takes a turn well from a copy's state (the phase jumps seen when the
near rule moved bosses before native boss sync), and that 20 s is a good length. Check: two players fight Phantom
Ganon; each gets his ball in turn and can send it back; Volvagia, Morpha and Twinrova go for each player in turn.

## A boss stuck in one move (tracker row 149, 0.11.6)

King Dodongo rolled forever (Rolling_Start, Rolling_Loop_Start, Rolling_Loop, never Rolling_Impact or Rolling_End) on every screen and the fight could not be won (row 138 host log, 0.11.4).

- **Root cause.** `IsBoss` was any `Enemy_DungeonBoss_*` name, so a boss *part* was a boss of its own with its own server owner and boss lock. King Dodongo's roll centre (`Enemy_DungeonBoss_Dodongo_Attention_RollingCenter`) is made anew for each roll in every game; its owner was whichever game listed it first, and it reached King Dodongo's owner only through a later hand-over ask. Until then the roll centre in the boss owner's game was another game's copy (its brain skipped, its pose from that game), and the roll never reached its end. Nothing recovered it: a copy only mirrors its owner, the drift check reads the brain verb only, every hand-over path is closed during a roll (stun, life hits, the fight lock renewed by each sample), and a resync asked the roll again after each own hit.
- **Exact boss names** (`coop_objects_sync`): `IsBoss` is the real roots only; `IsBossPart` is a boss group's part that is no group root (Twinrova stays a boss); `IsBossOrPart` is the old meaning and keeps every life, hit, slot and animation rule. A boss part never linked to its root sends no boss lock of its own, and the native table gives a part its root's owner from its first frame (`BossPartRoot`). The server gives a group member listed in the last `part_fresh_us` (3 s) its root's owner at the link, with no ask (`parts_to_root`).
- **Stall check** (`CoopBossNative::Table::Hold`, every boss the native table runs: King Dodongo, Gohma, Barinade, Morpha, Bongo Bongo, Volvagia and the others). Our own boss (never a plain enemy) that holds one animation, brain verb, last action verb and life for `kStallSteps` (1500, about 25 s) while its AI keeps asking actions gets its brain verb set again (force) by our caller, sent to every copy like any change of ours, and logged (`held '<anim>' ... stuck, its AI chooses again`). At most `kMaxStallRechoices` (3) times per move; never in our event, while dying, with no life read, or for a copy. Only a fight move is judged (`StallJudged`, boss-die-0116): never a death animation (`coop::protocol::anim::IsDeath`: Die, Dead, Death as a word), never a cutscene's (`anim::IsEvent`: `C01-...`, `C03_00-...`, `AS-...`, any `Dm_`), never at life 0. Before, `e.dying` (the Director's outro) was the only death rule, so a boss in its own death move before the outro (the death event refused, late or waiting) could be forced out of it after 25 s; the test kill's Gohma was (`held 'Die' (brain 8, action 141, life 1)` x3). Every boss and part (Twinrova's sisters, Bongo Bongo's hands, Ganon) is judged by its own animation and life. A move whose animation changes or that takes a hit is never judged. A copy made ours whose AI did not run its body (each skipped request was answered as taken) chooses again once; one handed over in its own time (our stun, our event) is left as it is.
- **Server** (`boss_stall_us`, 40 s): a boss root whose owner's samples keep one animation, action verb and life loses its fight lock until the move changes, so a chase or the near-player rule can hand it to a game whose AI chooses from its own body (`boss_stalled`). The same fight-move rule as the game's (`coop/protocol/animation_words.hpp`): a death or a cut never frees the lock, so a dying boss is never handed over mid-death.
- **Tests**: `boss_native_test` (row 149 cases, with Barinade, Morpha, Bongo Bongo, Volvagia and Gohma; boss-die-0116: every boss and part held in a death or cut, then a live stuck move still chosen again), `session_test` (row 149; boss-die-0116), `objects_test` (row 149), `actor_events_test` (boss-die-0116: KeptDeaths).
- **Not proven in a game yet**: that a forced set of the same brain verb makes the AI leave the held move. Offline check: King Dodongo held in Rolling_Loop (a roll centre owned by the other game), the log line, then the animation changes.

## A stun of the copy's own game is its own time (tracker row 169, 0.11.8)

**Seen.** 0.11.6, two players (host E'tykalu, guest hiddenblitz), King Dodongo at his last life point: the guest's bomb went into his mouth, he lay down mouth open and could not be hit, for good. The host's own bomb later got him up and the next hit killed him; the death, warp and Goron Ruby cutscene then played for both. The guest's log: `stunned here, said to the owner` (his copy lying `Down`), the hand-over (`now ours`) and at once `its AI did not run its body as a copy: it chooses again`, then `ours held 'Down' (brain 12, action 117, life 1) 25 s with no hit: stuck` twice, until the host's stun took him back. In the host's log the copy played the guest's `Down` the whole time; his own copy's stun came from his bomb's end (`our own shot ended at it`), so its hand-over did not choose again and the fight went on.

**Root cause.** The stun is the boss's weak-point interrupt (King Dodongo: `DodongoCommon.interruptseq` on `DodongoCommon_IsEatBomb`, then `interruptweakpointhit` with his chance time), set by the interrupt action verb, not by the action request the copy wrap sees. So it runs in a copy whose brain is skipped: the copy's own game is stunned while the table counts no own time for it, because no hit id moved and no shot end of ours was read near him (a swallowed bomb ends inside him or is taken by him). The stun's `DAMAGE` of 0 then handed him over, and the row 149 rule took him for a copy whose AI never ran its body: its brain verb was set again (force), which ended the interrupt and with it the chance time, leaving him in its `Down` action at life 1, taking no hit. The stall check's re-chooses are the same forced set, so they could not get him out.

**Now** (module only). The walk's reading that asks the hand-over (the copy's own animation a stun, the owner's last one not) also tells the table every walk while that stun plays (`Sync::TakeOwnStuns` -> `CoopBossNative::Table::NoteOwnStun`; only a stun begun as the copy's own: one the copy began as the owner's is never told, also not in the walk or two the copy still plays it after the owner's sample left it): the copy runs its own changes during its own stun and `kReactSteps` after its last frame, as after our own hit, and a hand-over in that time keeps its stun (no re-choose). The stun reading itself names every boss's stun (read from the AS files): Stun, Down, Fall, Faint, Chance, and the words starting with ChanceTime or DownTimeReaction (Morpha `ChanceTime`, `Chance_time_St`; Volvagia `ChanceTimeDamageStart`; the Poe sisters `Chance_St`, `ChanceTime_Loop`; Phantom Ganon and Ganondorf `DownTimeReaction_*`), so those stuns also ask the hand-over and run as their own; Gohma's `ChanceAfterAttack` and `Attack_Chance` are her own moves, not a stun. Log: `its own stun in our game (the owner's is not stunned): the copy runs its own`; the 10 s line `(N late, M hits by our shots, K own stuns; ...)`.

**Cases sharing the cause** (a stun the copy's own interrupt runs, with no own time): King Dodongo's bomb or bombchu in his mouth; Gohma's eye (seed, nut) when no shot end is read near her; Bongo Bongo's hands and his `Down`; Barinade's `Stun_*` and `Down_Tentacle_*`; Phantom Ganon and Ganondorf down after an arrow or a reflected ball; Twinrova's `Down_*`; Volvagia's hammer chance time; Morpha's chance time (the hookshot pull); Ganon's `Down_M_*`; the mid-bosses' stuns (Lizalfos, Gerudo thieves, Big Octo, Flare Dancer, the Poe sisters). All go through the one reading above. Plain enemies (Dodongos that eat bombs) are not on this path (`!plain`). Solo and co-op idle: no copies, nothing told.

**Tests.** `objects_test` (row 169: told every walk while it plays, never for the owner's stun, also not when the owner is up a walk before the copy, nor for our own boss; the stun names), `boss_native_test` (row 169: own time, a hand-over during it chooses nothing again, counted once; without it the row 149 re-choose stays). **Not proven in game:** two players at King Dodongo, the guest's bomb in his mouth stuns him, the boss goes to the guest and the guest's hits end him (screenshots on both games: the guest's sword hit taking him from `Down` to his death, the host's screen showing the same).

## Battle manager orders: one manager decides for every game (row 222, Twinrova, 0.11.11)

The owner's report: the Twinrova fight got stuck, the sisters held in an attack. Read from the game's own files and
main (build e0f3ccfa; no game run yet):
- The fight is run by a third actor, `Enemy_KotakeKoumeBattleManager`, the group's root (Kotake and Koume are its
  parts). It has no BSA, no Life and no AS, so the native boss sync never covered it. Its AI node
  `ExecuteKotakeKoumeBattleManagerAI` (vtable main+0x49a8130; update slot 30, main+0x2720960) picks the fight from
  its own game's Link and tells each sister what to do through the game's message manager (main+0x379740, the
  manager `[[main+0x4cba700]]`): a 0x18-byte request naming the sister's actor id (`[client+0x3e8]`), type
  0x70210000 or 0x70210001, and a payload copied from the manager node (+0xb8). Six send sites, all in that node
  (main+0x27212e0 to main+0x27227c8).
- Each sister's `ExecuteKotakeKoumeReceiveMessageProc` (vtable main+0x49a8568) takes them in its message handler, slot
  39, main+0x2723f80 (x0 the node, x1 the message: +0 the sender's id, +4 the type, +0x10 the payload; main+0x2fa43d0
  copies the 0x16-byte payload into node+0x54). Type 0x70210000 writes the blackboard keys
  `DungeonBossKotake_CurrentBattleState` (s32), `_CurrentRollType` (s32), `_AttackStartPos` (vec3), `_IsMainMove`
  (bool; `_IsPreMainMove` gets the old value); 0x70210001 writes `_IsUnderIntervalThreshold`. The sisters' action
  sequences branch on those keys (`LandBattle.actionseq`). So their battle state came only from these two messages,
  from each game's own manager: a copy's verbs were the owner's (native boss sync) but its battle state its own
  manager's, and after a hand-over the new owner's sisters could start an attack that waited for an order their
  manager never gave.

The fix (`lichii/hook/coop_boss_orders.h`, Hookshot patch 0036, wrap row 10, protocol 16): the handler is wrapped.
The owner's game lets each order run and keeps it; it goes out in that sister's own samples (component 23
`orders`, [protocol.md](protocol.md)). A copy game skips its own manager's orders once the owner's first has come and
puts the owner's into its sister through the same handler, called by our caller (order 46) on the game's calc thread
with a message block of its own (made once with the game's malloc), each order once and in the owner's order. At a
start, a hand-over or a gap it takes the owner's newest order of each type. Made ours, our own manager decides from
then on; but its own orders were skipped while we were a copy, so it believes the sisters took orders they never did
(its next order could wait for a state it thinks it gave). So its newest skipped order of each type is put into the
sister first, and sent as ours: the sisters then stand where the manager that now decides thinks they do. Until the
owner's first order comes (a new copy, an older owner) its own orders run, as before. The copy's
manager itself still runs (its SyncLife, its damage field); only its orders to the sisters are the owner's.
`LICHII_COOP_BOSS_ORDERS=0` turns it off. Option C (enemies-01110: the server moves a group whose root is flagged
`battle_manager` only from an unfit owner) stays the fallback: a game flags the manager only when it does not share
orders (no patch 0036, or switched off; `PresenceFlagsBattleManager`), and the server keeps the flag once any game
sent it, so one game without A keeps the group with its owner; with A in every game it hands over as any boss group. Log lines: `coop: bosses: battle orders: ...` (counts every 10 s),
`...: the owner's came: our own manager's orders are skipped`, `...: its receive node 0x...`.

Other battle managers (checked in the game's files, romfs of the same build): no other actor runs a battle manager.
`ExecuteGroupBattleManagerAI` (vtable main+0x49a3090) is in main but no actor's AI uses it. Its client side,
`ExecuteGroupBattleManagerMessageCommunication` (main+0x49a3258, handler slot 39 main+0x26f5cd0), is only in Gohma's
larvae (`Enemy_Gohma_Larva.utility.root`, blackboard `Enemy_GroupBattleManager_IsEnable`/`_Order`, the
`LandBattle_GroupBattle` sequence); with no manager no order ever comes, so the larvae fight on their own AI (the
native sync and Mover as any enemy). Nothing to wrap; a game update that adds a manager would need a row of its own.
Twinrova merged (`Enemy_DungeonBoss_Twinrova`, phase 2) has no receive node and no manager link: her fight is her own
AI and action sequences (`LandBattle`, `LandBattle_Climax`), which the native boss sync carries as any boss (she is in
the boss lists, coop_boss.cpp). The manager's orders matter only in phase 1.
A new game (the main base changes, or a new process: `Reset`) drops the parts, the message block (the old game's heap)
and a call in flight, as the boss table's own block.
The sisters' own messages to each other (`ExecuteEnemyCoopWriteBlackboardReceiveMessage`, types 0x3ddc000e/f) are
not orders and are left to each game.

**A part cut loose keeps its group's fight (twinrova-01112, proof run 20261123-001227).** At the merge both games remove
the manager and the sisters, so the server forgets the group's root and Twinrova is a root of her own. The server keeps
a group's fight lock on its root alone (`mark_fight`, `in_fight`), so she came out with none: "out of a fight" mid-fight,
and the out-of-fight chase rule (issue 101, `a copy chased its own player`) moved her from player 2 to player 1 while
her group's owner was player 2. Now `Session::unlink` and `Session::forget` give a member cut loose the root's lock
(root forgotten, member listed as its own root, member moved to another root, which then takes it on). The rule is the
server's, for every group (any boss whose root leaves or is regrouped while a part stays); the one seen in a run is
Twinrova's merge. Test: session_test "row 222 follow-up: a boss part cut loose ...".

Not proven in a game yet: the probe run (two games, hs-twinrova-native) must show the wrap's first-words check pass
(`coop: bosses: battle manager orders shared (wrapped)`), `battle orders: ours sent N` in the owner's log and
`N owner's put in, M own skipped` in the copy's, and both games' sisters in the same attack through a forced
hand-over.

## The fields Twinrova's shots leave (fix-twinrova-field)

**Seen** (two games, phase 1): the owner's 21 ice beams left 18 fields of ice on the floor, the other game's 20 left one.
Fire: 15 fields there from 22 beams, but 1.5 to 5 m from the owner's.

**Cause (read from main, build e0f3ccfa, and from the logs).** The beams and the balls are split shots: every game makes its
own. The field is an actor of the shot's own Shooter (key `ChemicalArea`, node OneShotShooterShootShockwave,
main+0x2941170), left by the shot's own AI under what it hit, or where it met the floor. A copy's shot does not hit the
owner's Link: it flies on, so a field came only from the floor behind that Link, and the owner's was never sent. Not
known: why the ice beam's floor hit leaves nothing in the copy (the fix does not need it).

**Fix (module, OBJECT_SAMPLE component 51, no version change).** The owner sends each field its shot left, with the
shot's record. A copy's shot leaves none of its own (prepare and shoot are answered as taken, so its AI goes on); the
copy's caller makes the owner's with the same two verbs of the copy's own shot's Shooter (prepare main+0x2eb1ed0, shoot
main+0x2eb2a40), at the owner's place. If that shot does not fly here within 1.5 s the field is left out and logged. An
owner that does not send them, and co-op idle: every shot leaves its own, as before.

**The end of a field (seen: two games, A399).** A field ends early in the game whose own Link it catches, so the
owner's was gone while the copy's, which had caught nobody, ran its full time. The owner now also sends the seqs of
its fields still up, and the copy puts its own to sleep (`OneShotShootableRequestSleep`, main+0x2eb26b0) when its
seq leaves that list, when no news came for 3 s, or when the boss changes hands. Not covered: a copy's field that
catches the copy's own Link still ends there first. The sleep is asked only while the boss part and the shot are still live actors. Assumed, not seen in a game: a field that is over has its
record out of states 2 to 4. Code `coop_boss_fields.{h,cpp}`;
log `coop: boss fields: ...`. Tests: boss_fields_test, codec_test (component 51), objects_test.

| Case | Covered |
|---|---|
| Koume's fire beam, Kotake's ice beam | yes |
| A beam a Mirror Shield sends back | no: it is the reflecting player's own shot, made in that game only, and so is what it leaves |
| Twinrova's fire and ice balls | yes, the same key; not checked in a game |
| `GuardBreakBullet` of the beams and balls | no: it acts on the Link that guards, in that player's own game (assumed) |
| Ganon's and Phantom Ganon's thunder (`Child`, `Shockwave`) | no: made where the shot itself strikes, not under a player |

## Where a boss's bones look: the sisters' broom and their beams (fix-twinrova-beam)

**Seen** (two games, Twinrova phase 1, the guest watching): Kotake's ice beam goes into the owner's Mirror Shield and
comes back; the guest sees neither. The guest's log has every beam made (none refused or dropped), so the shots above
work. But the beam ends short: the owner's reached its target about 25 m off, 13 to 24 degrees down; the copy's hit the
floor after 12 to 17 m, 24 to 32 degrees down, with the same heading within 5 degrees.

**Cause (read from main, build e0f3ccfa, and measured from the logs; not yet shown by a run with the fix).** The beam
is bound to the broom's tip and flies where the broom points. The attack turns the broom at the target with the node
ExecuteLookIKActivateAndSetLookTarget (enter main+0x2727900, update 0x2727a10, leave 0x2727aa0; controller `Broom`).
A copy's own AI is held and nothing carried the look-IK, so the copy's broom kept the bare animation's pitch.

**The first build of this never worked (fix-twinrova-beam-guest-0152, 0.15.2).** Seen in a two-game run: 0 of 12 beams
reached the player who does not own the sisters, each ended 5 to 15 m short, and neither log had one `boss look` line.
The game makes 9 arbiter indexes in every look-IK component (main+0xa646e0, from its set-up main+0x2e55380); the owner's
reader took a count over 8 for no component, so nothing was ever sent for any boss. The unit test's fake body had 1.
The sisters' node uses index 3 or 4 (main+0x2727bd0). Now all are read, those that are on go first (a sample holds 4).
**Nor did the second (fix-twinrova-beam-guest-r2-0152).** Five beams in a two-game run: each 8 to 16 m short, no `boss
look` line. The reader took bit 1 of the slot's flags (+0x34) for "on". Activate sets bits 0 and 1, the component's update
(main+0x804760) clears bits 1 and 2 of every slot each frame and aims by bit 0, and only deactivate clears bit 0. Our walk
reads after the update, so every look read as ended and no copy made a call. Now bit 0 is read (found by Geno).
**The third put the look on, and the broom still did not turn (fix-twinrova-beam-guest-r3-0152).** The guest's log has
every look and its end, yet 0.8 and 1.6 s into a beam the broom's tip was at 147.1, as with no look at all (the owner's
149.2). Not a late look: the owner's shot and look come in one sample, and the look is on before the shot is made. The
calls only fill the component's slots; its update (main+0x804760) puts them into the look controllers the solver
(main+0x2edf60) reads, and the actor's calc leaves that update out while the model set's warp bits are set (+0x228 bits
0-1, main+0x2c1ea74). Our place setter for a copy (main+0x4c6580) sets them every frame. Now the copy also writes the
controller's entry each frame, as the update does, for the controllers its owner sent and no other. The deactivate call
clears that entry itself. A stop of the class the update drops each frame is dropped once, by the game's own call.
The same holds for any look-IK of any copy we place: its own AI's look turns nothing either (not changed here).

**Fix (module, OBJECT_SAMPLE component 45, no version change).** The owner sends a sister's look-IK slots that an AI
node gave a place. The copy makes the node's own calls on its look-IK component: activate (main+0xc71a20), the place
each frame (main+0x767dc0, eased over 100 ms) and into the controller's entry, deactivate with the owner's own mode (main+0x890ef0). An owner whose
component stops, or a boss made ours, lets go, and its own AI aims again. Nothing is asked with co-op idle.
Code `coop_boss_look.{h,cpp}`; `LICHII_COOP_BOSS_LOOK=0` turns it off. Log: `coop: boss look: ...` per start and end, `our
<boss>` in the owner's game and `copy` in the others' (`copy ... hears its owner's look` when it arrives), and once per look, 20 frames in, `copy ... turned by the game to X Y Z
(stops N), asked at X Y Z`: the place the solver last took. The same place twice: the broom turns. Stops over 0: an
animation holds it.
Tests: boss_look_test, codec_test (component 45).

| Case | Covered |
|---|---|
| Kotake's ice beam, Koume's fire beam | yes, the same node and controller (fire was measured short too) |
| Volvagia's fire breath | not yet: the same node (controller `Default`), but only the sisters' look is sent (`SendsLook`) until it was seen in a game |
| Nabooru's Iron Knuckle | no: its node (ExecuteLookIKArbiterActivateByTargetSlot) follows a target slot of its own game and holds no place |
| Barinade's beam | not this cause: it is steered in each game. Her aim uses the same node on her copies too, so her look is not sent (`SendsLook`) |
| The beam a Mirror Shield sends back | **no**, see below |
| A beam taken in by a player who does not own the sister | it flies the owner's line, so it reaches a player who stands on that line, in their own game (one hit: the owner's game sends none for a boss that is not steered); not seen in a game yet |
| A sister aiming at a player who does not own her | **no**: both sisters run in one game (`boss_parts_follow_root`) and go at that game's own Link; they go at the other player when that one owns the fight (the owner down, dead or away) |

**The reflected beam is not shown to the others.** The shield of the player who reflects makes it, in that game only
(`Twinrova_Bullet_IceBeam_MirrorShieldReflect` and the fire one; nodes SelectorMirrorShieldReflectAndAbsorb,
ExecuteMirrorShieldReflect main+0x2733da0). It is no shot of the boss's Shooter, `coop_enemy_shots.cpp` knows no such
name, and `spawn_guard.cpp` refuses to make one: it needs the reflecting Link's shield, which a puppet does not have.
The shots a copy can send back (`coop_shot_reflect`, [objects.md](objects.md) "Shots sent back") are balls, not beams.
Its hit on the sister does reach every game (row 178). Showing it needs its own design.

## Mirror Shield state: the manager reads the shield of the player who reflected (fix-twinrova-0140, 0.14.0)

Phase 1 of Twinrova moves on when her battle manager (Enemy_KotakeKoumeBattleManager) sees the Mirror Shield of the
actor it targets charge and fire: its AI query QueryKotakeKoumeGetBattleTargetMirrorShieldState (calc main+0x2a455e0)
asks main+0x3062350, which reads the target's EquipmentUser slot 4 (the shield) and returns the shield's state
(`[[[shield+0x270]+0x3c8]+0x31c]`, 0 with no shield). With one manager for every game (above), that manager is the boss
owner's, and it reads the shield of the actor it targets in the owner's game: the owner's own Link, or another player's
copy, whose shield never charged (the beam hit that player's real shield, in their game). The first blast's hit is
replayed (row 178), but the state after it never came: the sisters circled in their runprovoke
(`Move_Attack_Charge`, "25 s with no hit: stuck") until the room was left (player log 20261209-060645, report #532).

- Each player sends their Link's shield state in PLAYER_SAMPLE component 11 (`shield_state`, u32; no protocol bump,
  older builds skip it), read by the same chain (coop/host/mirror_shield.hpp, PlayerReader); a change sends a sample.
- main+0x3062350 has one caller, the query. It runs in wrap 13 (HOS_COOP_WRAP_BOSS_SHIELD; v3 patch 0083, patches-v4
  0037 site coop.wrap.bossShield). Phase 0 finds the target (the link x0 points at); phase 1, when the target is
  another player's copy (CoopNativeGuard::CopyOf), answers that player's carried state (lichii/hook/coop_boss_shield.h);
  a player who sent none (an older build) keeps the game's answer. Our own Link and every other actor keep the game's.
- Log: `coop: bosses: Twinrova's Mirror Shield query wrapped` at the start; one line per change of target or answer,
  `Mirror Shield query: target P<n>'s copy, answered <s>` or, for our own Link, the game's state beside the module's
  own read of the same chain (they must agree: the proof that what each player sends is what the game reads).
- Related: the stage-2 shield blast reads the same query. Tests: mirror_shield_test (the chain over fake memory),
  codec_test (component 11), module_test (patches, wrap 13, the answer).

**The fight's shield, not only the target's (fix-twinrova-phase1-stuck-0141, 0.14.1).** A boss AI targets its own
game's Link (twinrova-222-2), so in the usual case the deciding manager asks about the owner's own Link, and the rule
above (a copy target only) still answered the owner's idle shield when the other player blasted: the same loop
(Dyson 12-08; with bpt-4 each player duels one sister, so about half the blasts come from a player who is not the
manager's target). Now the wrap answers the fight's shield (`CoopBossShield::Fight`): the candidates are our own Link
(live read), each remote player with a copy here and a carried state, and each local co-op seat's Link (live read,
`state_of_parts` on its listed table). The answer follows ONE player's whole cycle: the first whose state leaves 0
(the target's own first), until it is back at 0 or that player is gone, then the next; with no shield active, the
target's own value (the game's for our Link). 0 is the neutral value (the game's own answer for "no shield"). A
non-player actor keeps the game's answer; solo or co-op off: the wrap returns first. The same holds for the sisters'
own action sequences and merged Twinrova (one query). Players in the scene are in the boss room during the fight
(boss rooms pull everyone in). Log: `Mirror Shield query: target ..., answered N (P<n>'s cycle | our Link's cycle |
nobody's shield active; ...)`. Test: module_test "follows one player's whole shield cycle". Open: a shield state
shorter than one sample gap can be lost on the unreliable sample channel (the keep-alive resends only the newest).

**A cycle cut by a down, a death or a load does not hold the fight (fix-twinrova-reenter-charge-0152, 0.15.2).** The
game sets a shield's state when its move begins (main+0x2732d90) and takes it back to 0 only when that move ends
(main+0x2732fb0). A player who goes down, dies or loads in the middle of one may never get there. Their last state
then answered for the whole fight, for whoever the manager targets, until their copy was gone (they left the session),
and the sisters' own net was off meanwhile (it waits while `Fight::Held`). Now a player who is not up (DBNO_STATE) or
is away (PLAYER_STATUS: dead, loading, paused, a menu, a cutscene) is no candidate, and a cycle cut by a down, a death
or a load reads 0 until that player's shield has read 0 once (`CoopBossShield::Table`; our own Link: `Own`, down or,
in a session, dead). Solo is unchanged. Test: module_test "a shield cycle cut by a down". Not covered: a split-screen seat's own down.

Not proven in a game yet: two games, Spirit Temple boss room with a Mirror Shield; the player who is NOT the boss
owner charges and fires the shield into a sister, and the fight goes on to the next phase.

## Variations: the owner's attack variation reaches every copy (row 222 part 2, Twinrova's fire/ice)

A boss move asked "by plug" carries a short name the game adds to the action's command (main+0xbe070 builds
`RangedAttack` plain = Fire, `RangedAttack:Ice` = Ice, and the feints `1FeintFire` ...). Before, only "by plug or not"
was sent, so a copy named whatever plug its own AI last asked for that move: Twinrova's copy threw ice for the owner's
fire (probe 2, run 20261123-055243). Every boss move with variants had the same gap, not only Twinrova's.

- Owner: the action-verb wrap reads the plug name of every request (`CoopBossNative::PlugName`), and the table keeps
  it with the change; the boss sample sends the names of the action changes in its recent list as OBJECT_SAMPLE
  component 24 (`BossVariants`: per change its seq + the name, empty = asked plain; at most 8 names of 32 printable
  characters). No protocol bump: an older peer skips the unknown component and keeps today's behaviour.
  The server decodes each sample and encodes it again to forward it, so a server older than component 24 drops it:
  every copy then counts its put-ins `not known` (no `named`, no `plain`), as in the two-game run on 2026-11-24
  whose server was built before component 24. Host with a server of the same build as the module.
- Copy: the name of the change it puts in (also a resync and a restart) decides the plug: empty -> no plug, even when
  its own AI's last plug was `Ice`; a name -> written once into a name pool and asked with that address; no name (an
  older owner) -> its own AI's plug, as before. The first pool (16 slots of 40 bytes) follows the request in our block;
  when every pool is full the game's own malloc gives another (`native boss sync: variation name pool N at ...`), so
  every boss of a run keeps its names (the game's plug names are a bounded set; a pool lives as long as the game, as
  the block). Only past 16 pools (256 names) does a name fall back to the copy's own plug (noted once). A move kept (not asked again) also compares the variation, so the same action in another variation is a
  new move.
- Tests: boss_native_test (owner keeps names by seq; plain, named and unknown put-ins, more names than a pool across two bosses, past the last pool, a resync), codec_test
  'component 24' (round trip, an older build skips it, refusals).

Not proven in a game yet: hs-twinrova-fire must show fire for fire and ice for ice on the copy, the floor on both
screens. Merges only after the owner's OK on component 24.

**The node and the places (row 222, LANE1 runs 20261123-115945 and the diag run 20261123-160338).** With the right
name the copy still lost ice shots and aimed its floors at neither Link:
- Twinrova's bullets and floors are made once when the room loads and reused (12 creates on each game, none stopped):
  a missing shot is never a create we stopped.
- An AI node keeps its own choice of a move's variation. The copy's two `Ice` put-ins were the same bytes but for the
  node: through its StartBattle node the IceBullet came; through its own 121 node, whose own AI had just asked the
  plain (Fire) shot, `Attack_L` played and nothing was shot (both failed put-ins of run 115945 used that node too).
  Fix: the table keeps each node's own last choice of each move it asked (node, slot, verb -> variation, `OwnVariants`;
  a node that chose Fire and then asked another move still holds its Fire), and a named or plain owner's move
  never goes in through a node that chose ANOTHER variation of the same move: the slot's last node, the last node, or
  another node of its own instead (only when every node conflicts, the move's own, as before).
- An ask by plug names its places too (the owner's `Ice`: the Link it aims at and a second point), but component 20
  leaves them out for an ask by plug, so the copy's move aimed at nothing (probe 3 showed the same: a place whose first
  float is NaN is none, and the shot dropped straight from the hand). Component 20 stays as it was (an older copy puts
  its own plug in only for an action with no place); the named ask's places go with its name in component 24, and the
  copy puts them in with the named plug, also when the move starts over as ours (row 178 restart).
- The put-in line names the node it used and why (`node 0x...: its node of this move / its slot's last node / its
  last node / another node of its own / ... though it chose another variation`), and the boss summary counts the
  put-ins moved to another node and those with no such node left (the case still open).
- Related cases, all by the same code (every boss and mini-boss on the native sync, no name list): Koume's and Kotake's
  own shots before the fusion, the fused Twinrova's fire, ice and feints, every move a boss asks by plug name in more
  than one variation (StartBattle and other named moves keep working: a node whose last ask was another move never
  conflicts), the resync and the restart of a move (same AskFor with the variation). Plain enemies are not on this path.
- Tests: boss_native_test (a plug ask's places go with its variation; AskFor never picks a node that chose another
  variation; a copy puts `Ice` in through a node that did not choose Fire, with the owner's place; then plain through
  its shot node), codec_test (component 24 places: round trip, none on a plain name, finite only).
- The places' kind (run 20261124-011531, LANE1 FAIL: as a copy, A got all three of B's 121 put-ins with the right
  variation and node, with the owner's places, and shot nothing until it became the owner). The game's request
  function (main+0xc09f0) takes the request's word at 0x34 (the game's default 0x10, kept when the request says 0x10)
  and keeps it in the move's slot with the places. Each asking node sets its own: Twinrova's 121 node asks with 0
  (places: Link and a point off him), another of her nodes with 0x10 (Link and a point 0.8 above him); verbs 28 and 80
  ask with 0x10. Our put-in always wrote 0x10, so the owner's places went in under the wrong kind and the move spawned
  no FireBullet or IceBullet; with no place (probe 3) the kind was not read and the node aimed by itself. The owner now
  sends each ask's kind in component 24 (plain and named), and the copy puts the owner's action in, and starts a move
  over as ours (row 178), with that kind; with no kind from the owner, the kind its own AI asked that same move with,
  else 0x10 (KindFor). The other words of the request (0x44, the bytes after the flags) are not read by the function.
  Related cases, same code: every boss move put in with places (plain or named, every boss on the native sync), the
  restart, and the copy's own late asks (Table::Ask). Tests: boss_native_test (KindFor's order; the owner records the
  kind; plain 0 and `Ice` 0x10 put in with the owner's kind; no owner's kind: its own AI's; the restart keeps it),
  codec_test (the kind's round trip).

## A copy's own asks of the owner's move run (row 222, Twinrova's copy fired nothing)

With the variation, node and place kind right, the copy still spawned no FireBullet or IceBullet while the other game
owned Twinrova, and fired at once when it became the owner. The cause: the owner's AI asks its move (verb 121) every
frame, and its module runs the move on from those asks. A copy skipped every own ask (answered as taken) and got only
the owner's put-ins, sparse over the network (a second put-in in the same frame answers busy). Without its per-frame
asks the move went PreAttack -> Attack_R with no shot. Her bullets are split shots (each game shoots its own copy's),
so a copy that never reaches the shot shows none.

Now a copy's own repeat (changed 0) of the move the owner's last put-in named (the same slot and verb) runs in the
game, through its own node, with its own places and kind (it aims at its own Link, as a split shot should). When its
plug is another variation than the owner's, the wrap writes the owner's into the request first: its name from our
pools, or no plug for a plain ask. A name not in a pool yet is skipped as before. While its own asks run the move
(within `kOwnMoveSteps` frames), the owner's repeats of it (changed 0) are left out; the owner's starts and other
moves go in as before, and the copy's own asks of any other move are still skipped. Its own starts of the move
(changed 1, its AI asking it again after it ended) stay skipped: only the owner's start a move, or a copy would fire
twice (review). Owners and solo games never take this path.

Same path, same fix: every boss move on the native sync whose module needs its AI's per-frame asks. From the
boss-share list: Twinrova phases 1 and 2, Phantom Ganon (bolt, shockwaves, light ball), Ganondorf (row 211), Ganon,
King Dodongo's breath, Flare Dancer, Volvagia's rocks and Barinade's beam. Not this path: owner-only minions and shots
(Gohma's eggs, King Dodongo's babies, Big Octo's child, Meg's dummies, Octorok and scrub shots).
Counts in the boss log: `copy_own_move`, `own_move_renamed`, `owner_move_left`. Tests: boss_native_test (the own ask
runs renamed to the owner's 'Ice', an own 'Ice' runs as it is, the owner's repeat is left out, another own move is
skipped; the owner's next move still goes in and then the old move's own asks are skipped again).

Two-game run on 2026-11-24 (this fix): both copies fired phase 2's bullets, and a mid-fight hand-over fired once.
One copy's Attack_R fired nothing: it put the move in with its own learnt plug (plain), because no variation came
(`0 named, 0 plain, N not known`). One probe with that game as owner showed the owner reads every plug name
(`owner's variations kept N (plug names read N, not read 0)` in the boss log line). The variations were lost at the
lane's server, built before component 24 (above). A second run with a server of the same build: every copy put-in
had its variation (0 not known), the copy's Attack_R fired its FireBullet, and every copy bullet matched its attack
(Attack_L Ice, Attack_R Fire) through two hand-overs. Not this row: right at a hand-over a copy played an attack with
no bullet twice, and one copy showed fewer attacks than its owner in the same stretch (next section).

## Twinrova hand-over: attacks lost (0.12.0)

Seen in the second row 222 run: right at a hand-over a copy played an attack with no bullet (one Attack_R, one
Attack_L), and a copy logged 4 attacks while its owner logged 6. Two causes, both in `Table::Publish` at an owner
change:

1. Tried and taken back: keeping the own asks (each move's node, plug and variation, `AskFor`) across a hand-over,
   and the owner learning its own asks. Lane run NEXT36: a former owner made a copy put the owner's Attack_R in
   through a node its AI had named while it was the owner, and 0 of 3 fired a bullet. The node its own AI names as a
   copy works (NEXT29). So the owner learns none, and a role change keeps the copy's own (forgetting them there put
   the copy's attacks in through another move's node, no bullet: NEXT29 copy to copy, NEXT36b and NEXT48 owner to
   copy). A brain change forgot them, as an owner too (row 177's review), and NEXT48 showed that this also lost the
   attack's node (no bullet after a brain change); the same node came back after a forget. Now the own asks are kept
   per brain verb: a brain change puts them away under the verb they were learnt in and takes out the new verb's.
   A node learnt in one brain verb is never named in another (row 177 stays fixed); back in a verb, its nodes are named
   again (unit test NEXT48; game check pending).
2. The new copy started again from the new owner's first state (a resync: only the move it is in now). Every move the
   new owner made before that state reached us was lost. A new owner counts on from the last state it had of the old
   owner, so its changes up to our newest seq are ours when it had all of them. Now the chain we held is kept (our own
   state as the old owner, the old owner's last state as a copy), and when the new owner's first state holds our newest
   change unchanged (`ContinuesChain`), the changes after it are made in order; a copy that stays a copy also keeps the
   old owner's moves still queued. Any change both hold that differs (it had not had all of ours): a resync, as before.
   The log says `the new owner goes on from seq N`.
3. NEXT49 (4 of 11 copy attacks fired). A copy's attack whose owner's window held none of its own AI's asks of
   that move fired nothing, whatever node put it in (5 of 5 such windows in NEXT48 and NEXT49). The copy was not
   cut short: those windows were as long as the ones that fired. After hand-overs the copy's own AI runs its move
   cycle out of step with the owner's, and the shot needs the copy's own asks of the move (row 222). Now a
   Twinrova copy's own start (changed 1) of a move other than the owner's current one in that slot is answered
   busy (`kActionSlotBusy`), for 60 frames at most, so its AI waits at that start. When the owner's move reaches
   it, the start is taken as before and its own asks of the attack run. The log says `own start of verb V held`,
   `asked again after busy` and how each hold ended, and the summary line counts them. Not yet known: whether the
   game's AI asks a start again after a busy answer (the next lane run shows it; if not, another lever).
4. NEXT49 A 9588: made ours mid-attack while its own AI had already asked another move as a copy. Row 178 started
   the attack over as ours, sent it to every copy, and then our own AI's next ask took the boss on: the copies
   played an attack the owner never made, with no shot. Now, on Twinrova, when its own AI's last ask in that slot as
   a copy (or its own start held now, item 3) was another move, its AI goes on and nothing is started over
   (`PlanMadeOurs`, `own_ask_other`). Other bosses restart as before (row 178). Log: `its own AI
   already in verb V: its AI goes on`.

Review of the above (on top): the own asks follow the brain verb the game itself is in (BSA+0x28, read at each step and
at each own ask), not the requests for one. A copy's own change (its stun, an event, before an owner's state) counts too,
and a request the game puts off (main+0x6733b0, not forced: kept at +0x2c) does not. A held start is over when its AI asks
the owner's move on, runs in its own time, changes brain verb, or asks it no more for 120 frames; before, an old hold made
a hand-over skip the start-over (row 178) and capped a later start at once. The last-node fallback (`own_node`) is still
named in a brain verb that has no own ask yet, as before 0.12.0.

No protocol change. Solo play and owners are not touched. Not covered: a copy made
the owner drops the old owner's moves still queued (its own AI runs the boss from here). Tests: boss_native_test
("Twinrova hand-over": a former owner's nodes are not the copy's, a copy keeps its own across role changes; both moves the new owner made are put
in, in order; `ContinuesChain` refuses a chain that differs or lacks our newest change; NEXT49: made ours with its
own AI in another move goes on, and a copy's own start of another move than the owner's waits).

## Boss shots: the copy's own AI goes on with the owner's (rows 222, 286, 0.13.0)

Since 0.12.0 the owner's game decides every shot of a boss's Shooter component (patch 0045, `coop_boss_shooter_table.h`):
the owner sends each prepare, shoot and sleep its game took, and a copy makes the same ones through the game's own
functions. A copy's own AI calls were answered "nothing free" (prepare -1, shoot and sleep false) and not run.

**Cause (read from main, build e0f3ccfa, and the sisters' AI files).** Koume's and Kotake's beams and Twinrova's
bullets are shot from the boss's own attack module (`Kotake.action.rangedattack`, `DungeonBossTwinrova.action.rangedattack`):
`ExecuteShooterPrepareWithTarget`, then `OneShotShooterShoot`, then `OneShotShooterRequestSleep`. The Prepare node
(main+0x284fba0, its call of prepare at main+0x28500cc) stores the record and reports success only when prepare answers
>= 0; on -1 it asks again next frame and the attack waits there. So on a copy, every frame of the attack the sister's Prepare node failed:
she held her attack pose (row 222) and never reached her Shoot node. A copy keeps the params block of a shoot only from
its own AI's shoot call, so it had none, and every owner's shoot was dropped after 1.5 s as `no template`: the other
players saw no beam or bullet (row 286). It worked only where that game had shot before (as the owner, or before the
owner's first list came): "sometimes".

**Fix (module only, no patch or protocol change).** A copy's own AI now goes on with the owner's shots:
- its own prepare is answered with a record we prepared for the owner of the same key (each record once), so its node
  stores it and goes on to its Shoot node, as the owner's did;
- its own shoot carries the owner's next shoot of that key in its own call: the owner's key, our record for the owner's
  and the owner's place are written into the node's own params and the game's own shoot runs (no template needed);
  while our caller's shoot of that one is in flight it does not;
- its own shoot of a record our caller already shot for the owner (within 3 s) is answered true, as the game answered ours.
Anything else is answered "nothing free" as before. Owners, solo and co-op idle never take this path.
Log: `<boss>: shots: our own AI's prepare of key ... takes the owner's (record N)`, `...: our own AI's shoot carried
the owner's (key ..., owner seq N)`, and at the end of the 10 s counts line `own AI went on: N prepares given the owner's,
N shoots carried the owner's, N shoots answered as made`. Tests: boss_shooter_table_test (twinrova-fix-222 cases).

Same cause, same fix (every boss part on the native boss list that shoots through its Shooter): Koume's fire beam,
Kotake's ice beam, fused Twinrova's fire and ice bullets (both read), Phantom Ganon's light ball (the same three verbs; its node order not read), and any other boss whose
attack has a Prepare node before its Shoot node. A shoot or sleep the owner made with "the first prepared one"
(index -1) takes the key's lowest held record out of the held list (twinrova-286; before, it stayed there and a later
hand-over could put a flying bullet back to sleep).

**At a hand-over, who holds a record decides (twinrova-222, 0.13.0).** Read from main (build e0f3ccfa): the Prepare
node's enter (vtable main+0x49d66f0 slot 0, main+0x284fb20) sets its record (node+0x20) to -1 and calls
main+0x284fb90, and its update (slot 1, main+0x2850170) calls it again every frame. That call asks prepare only while
node+0x20 < 0; once the node has a record it never asks again, and the node finishes only when the game's ready check
(main+0x2eb4460, then main+0x3036770: the record's state +0xde == 1, its bullet alive) is true. The game's sleep
(main+0x2eb26b0) ends that state. Before, every hand-over put back every record a copy had prepared for the old owner,
also the one its own AI's Prepare node had been given. Made ours (a stun by our Link, an unfit owner, any hand-over rule),
that node waited on a sleeping record for good and nothing made it start again (the copy's AI is ours now): the sister
held her attack pose until the stall check (row 222). And the old owner's game never put back what its own AI had
prepared and not shot: those bullets stayed awake and used up the part's records, so later owner's prepares found
none free there. Now (`Table::Restart`):
- made ours: a record our own AI was given stays with it (not put back; counted as our own from then on), so its node
  goes on and its own Shoot node shoots it and sends it; the records nobody holds are put back as before;
- handed to another player: what our own AI prepared and has not shot or slept (`own_open`, kept from the owner's
  calls the game took) waits as an orphan (below);
- a gap in the owner's list or another owner while we stay a copy: the records nobody holds are put back; the one our
  own AI was given waits as an orphan (boss-3p G3, below).

**boss-3p G3 (3+ players).** Before, a new owner while we stayed a copy (A hands to B, we are C) or a gap in the
owner's list put back every record, also the one our own AI's Prepare node held; ours handed on put back our own AI's
open records. Nothing re-enters that node while the owner's move goes on: the native re-choice sets the SAME brain
verb, which makes no phase transition (crash-325). So when B then left or went down and C was made ours with a
resume plan, C's sister went on with her node waiting on a sleeping record: row 222's hang. Now such a record stays
awake as an orphan (`Table::Restart`, `TakeOrphans`): the owner's next prepare of that key takes it (no prepare is
made; the owner's shoot of it is carried by our node's own shoot), made ours it is kept for our own AI as above, and
our node's own shoot of it does not run before the new owner's list came. It is put back with the game's sleep only
when our own AI asks prepare of that key again (its node holds no record), when our own AI sleeps it, or after 5 s
unclaimed (`kOrphanMs`). Log: the 10 s shots line ends with `records our own AI held at a copy change: N kept
awake, N taken by the owner's prepare, N put back`.
Same for every player count: each game judges only its own part's role (2 players, 3+, a late joiner, a reconnect).
A new owner's first shot of a kept record: see twinrova-286 below. Log: `<boss>: shots: N record(s) our own AI holds kept for it, M of our own AI's open
records put back`, and the counts line ends `hand-overs: N held records kept for our own AI, M of our own AI's open
records put back`. Tests: boss_shooter_table_test (twinrova-222 cases).

**Attacks the other players still did not see (twinrova-286, 0.13.0).** Row 286 had cases with no hand-over at all.
All four come from the copy having no record of its own for the owner's shoot (`not prepared`) or no params block for
it (`no template`), read from `Plan` and `Table` (coop_boss_shooter.cpp, coop_boss_shooter_table.cpp):
- A copy that starts again (its first list from an owner, a new owner, or a gap of more than 8 calls or 3 s) made
  nothing old. But an owner's prepare that no shoot or sleep has ended yet is a bullet the owner holds awake now (a
  state, not a moment): its shoot follows, found no record here, and that attack was never shown. Now `Plan` makes the
  owner's open prepares on a restart (`OpenPrepares`, from the list's newest whole run; a shoot or sleep with index -1
  ends the key's lowest record, as on a copy's map), and a list that still holds the new owner's first shot is made
  whole. Moments (shoots, sleeps) of a list that does not cover are still never made late.
- Made ours with a record our own AI holds (twinrova-222): its prepare is put into our first list (our record, the old
  owner's place), so the copies (the old owner and a third game) make it and then our shoot of it.
- An owner's prepare whose params block this game's AI had not built yet waited 1.5 s at the queue's front, then was
  lost, and every later shot of that part waited behind it. Now a copy's own prepare of that key carries the owner's:
  the owner's asked record and place are written into the node's own params (as the shoot carry), the game's prepare
  runs, and the node holds the answer.
- An owner's shoot with no shoot block, of a record we hold: after 1.5 s it waits off the queue (parked, 3 s more) for
  our own AI's Shoot node to carry it, and the part's next shots go on.
Counts line: `... N kept prepares sent; started again with N of the owner's open prepares; N own prepares carried the
owner's, N shoots waited for our own AI's`. Same for every boss part that shoots through its Shooter (Koume, Kotake,
fused Twinrova, Phantom Ganon, Volvagia or Ganondorf where on the native boss list), and every player count. Not
covered: a copy's own AI prepare that ran before the owner's first list came (an older owner, or the first frames
of a late joiner) stays its own. Tests: boss_shooter_test and boss_shooter_table_test (twinrova-286 cases).
### Shots built from the owner's values (0.15.0, design-ganon-copy-shots-0144)

**Cause.** A copy repeated the owner's prepare or shoot only with a params block its OWN AI had built for that key (the
template). Ganon's ground shots, shockwaves and thunder are shot from nodes a copy's AI often never reaches, so the
owner's prepare was dropped after 1.5 s (`no prepare block of key ...`) and its shoot had no record: nothing was shown.
And a template's shot went our own AI's last way: the shoot block's vector is at +0x1964, the game copies it over +0x1948
as the shoot starts (main+0x263eb10), and only +0x1938 to +0x1957 were the owner's.

**Fix.** Nearly all of a block is constant. The owner also sends what differs (object component 39 `shooter_body`, for
0.4 s a shot): a prepare's bone name and value list; a shoot's class, value list and plain words from +0x1920 on. A copy
that has it builds the whole block (`BuildPrepare`, `BuildShoot` in `coop_boss_shooter.cpp`) and runs the game's own
prepare or shoot with it. No template is needed, and it is used even when there is one. A shoot our own AI carries gets
the owner's plain words when its node's class is the same. The two shoot classes known are main+0x4981588 (0x1980 bytes)
and main+0x49df468 (0x1998); any other class, or a list that is not laid out as we know it, has no body and takes the
template path as before, as do shots of an older owner. A prepare's name lies in our own block (16 names, never changed:
the game's record keeps the pointer). `LICHII_COOP_BOSS_SHOT_BODY=0` turns it off (nothing sent or used).

Log: `<boss>: shots: the owner's prepare of key ... made from the owner's body` (the first), `...: our shoot of key ... is
sent with no body (why)` on the owner, and in the 10 s counts line `N made from the owner's body, N carried with it`.
Tests: boss_shooter_table_test (ganon-copy-shots cases), codec_test (component 39).

### Shots on the owner's word (0.11.13)

Item 3's hold did not bring the copy's bullets back in step: the copy's AI still fires on its own time. Twinrova's
bullets are split shots (each game keeps its own copy boss's bullet), so a copy whose AI missed the window showed the
attack with no bullet. `coop_boss_shots.h` makes the owner's shots known in every game. **It reads only: no bullet is
woken, moved or put back by it.** The copy's bullets are woken on the owner's word by the shooter table (rows 222,
286, `coop_boss_shooter_table.h`, patch 0045): the copy's own AI calls of prepare, shoot and sleep are refused and the
owner's are run with the game's own functions, for every part of every listed boss. This file counts what came of it
on her bullets.

Her bullets are not made when she fires. Each is made once at room load through a create request whose handle the
game keeps, and stays kept (actor state 3, +0x2c). Her AI fires one by waking it (state 4). In the fight there is no
create and no call of the shoot code main+0xc16cf0 (NEXT65, NEXT66: the fight's bullets were the twelve made in the
intro, by address). What wakes one is her Shooter component (read in the game's code, not seen in game yet): prepare
main+0x2eb1ed0, shoot main+0x2eb2a40, request sleep main+0x2eb26b0. They also move the actor's flags (+0x30), the
actor manager's queue and the Shooter's record of the bullet. A write of the state alone leaves those three in the
old state, so there is none. A bullet that went to sleep is in state 6, not 3. The copy's wake through the game's own
calls is the shooter table's (above).

- Every game keeps the handles of its `Twinrova_Bullet_*` creates (CREATE_REQUEST) and reads each one's actor
  (request +0x08) at the next frames. The game's take of a made actor clears the slot, and the bullets are made in
  the intro, before she is listed: read later, none gave an actor (NEXT68). A slot that names another actor than this
  bullet (not written yet, or a failed create) is looked at for 60 s and never taken. The slot is not read again
  once its actor is known, since it is used for other creates, also another bullet's.
- A kept actor is used only while it still is that bullet: before every use its name (+0x260), its class (vtable
  main+0x4b25e18) and a state that is not a delete's (7 to 11) are read. Else the bullet is dropped (`lost`).
- The bullets go when her room is left in either phase (another scene than the one Koume, Kotake or Twinrova was
  listed in), and one by one as their actors go (a retry in the same scene). Leaving co-op keeps the bullets (a
  rejoin in her room sees no new creates) and forgets their shots: what flies then is no one's shot.
- The owner's game reads its bullets every frame. A wake (to 4) is one shot. The bullets awake now, each with its
  seq, name and place, go out in the boss's samples (OBJECT_SAMPLE component 29 `shots`, no protocol bump). An empty
  list is sent for 500 ms after the last one ends. The seq never goes back in one game, over hand-overs and rejoins.
- A copy counts each of the owner's shots once and pairs it with a wake by its own AI of the same name within 2 s:
  `paired`, `missing` (the owner's, no bullet here: row 286's fault), `extra` (ours, none of the owner's), `in no
  list` (it began and ended between two samples). An owner sample with no `shots` counts as an empty list.
- OBJECT_SAMPLE may come out of order. A sample older than one taken (its ownership's epoch, then its owner's time)
  is not taken at all, as a lost one, for every object: its verbs, orders, shots, brain list, strike, hit and life are
  all older than what came. A time more than 2 s behind is the owner's clock set back and is taken.
- A hand-over starts it again, also one back to the same player between two walks (the epoch): bullets in flight
  finish on their own and are no one's shot. The new owner counts from its next wake.

The log says `shots: the owner's came` per copy, a line per missing or extra shot, and a summary line every 10 s (`ours
sent`, `owner's seen`, `in no list`, `own`, `paired`, `missing`, `extra`, `bullets known`, `lost`).
`LICHII_COOP_BOSS_SHOTS=0` turns it off. Not known in game yet: that a bullet's actor has that class (else a note says
so once, and nothing is counted). Not covered: a first join in her room (the caller is added by the first session, the
slots are cleared by then), so no shot is sent or counted until the room is made again, and Koume's and Kotake's beams.
Tests: boss_native_test ("boss shots"), objects_test ("a late boss sample"), codec_test (component 29).

## A boss part another game killed dies in our game too (rows 257/258, Barinade crash, 0.11.12)

**Seen.** #258 (host log, kit 0.11.11; P2 owned Barinade): each of P2's five jellyfish kills was replayed twice on
the host's copy (`P2's killing blow replayed`, then `a hit the boss's game did not take: its life stays its game's`,
`dead in its owner's game`, the second replay). Its life stayed 1, and 3 s later (`kDeadGraceUs`) the copy was
deleted from outside (the 5 s line: `1 deletes`). Barinade's copy never saw a jellyfish die. One summary cycle after
`copy ... plays 'Phase4_St'` (the owner's verb 125) the game crashed: `exception 0xc0000005 (write 0x100000000000,
guest 0) at longshot.exe+0x72753`.

**Read from main** (build e0f3ccfa, main base 0x80020000; no game run): guest lr 0x80980a04 = main+0x960a04, in
main+0x9607f0, a member of the `ModelBind` component (string at main+0x95f60c). It clears the bound bone name: memset
of its buffer (`[this+0x88]`, length `[this+0x90]` - 1). Its caller main+0x960340 (lr main+0x960494) takes
`this` from main+0x2637340 (lr main+0x2637380), which reads the component as `[[actor+0x270]+0x18]` (main+0xf55ee0,
which may be null) and checks nothing. main+0x2637340 is a callback (stored at main+0x4980b78) of the update
main+0x2636f10 (vtable slot at main+0x4980ad0) of `ExecuteBarinadeJellyfishActionUnstick` (strings at main+0x2637024
`TargetJellyfishIndex`, main+0x2637104). It is called through main+0x2db8950 (lr main+0x2db89e4) on the jellyfish
its handle names. So the Unstick of her new phase reached a jellyfish with no ModelBind: `this` 0, buffer 0,
length 0 - 1 = -1 (crash registers x0 = x1 = x19 = x20 = 0, x2 = x21 = -1). That jellyfish was one we were deleting,
or had deleted. In the owner's game each jellyfish dies by its own death, which tells Barinade, before her phase
moves on.

**Now** (module only, `lichii/hook/coop_objects_sync.cpp`):
- A boss part copy (`IsBossPart`: Barinade's jellyfish and arms, Morpha's tentacle, Bongo Bongo's hands, Gohma's
  eggs and larvae, King Dodongo's babies, Twinrova's sisters, the mid-bosses' parts) whose replayed killing hit its
  game refused gets its whole life through its own Life step (`LifeWrite::direct`, never a write), once. The hitter's
  game judged the kill, so its own death runs here and tells its boss, as it did there. Log: `a killing hit the boss
  part's game did not take: its life N given to its own Life step (the hitter's game killed it; rows 257/258)`. The
  5 s line counts it: `(boss part kills to its Life step N)`.
- Its owner's dead remove then replays no second killing blow.
- A boss part whose boss is alive here is never deleted from outside after `kDeadGraceUs` (`Sync::HeldByItsBoss`).
  Its own death ends it. Once its boss is dead here, or not on the walk, the grace delete is the fallback again.
  A part still held `kHeldSayUs` (10 s) past the grace is said once, a leftover whose own death never ended it:
  `a boss part dead in its owner's game still here N s on: held by its boss <id> <boss>, not deleted (rows 257/258):
  <id> <part> life N`.
- Unchanged: the boss itself (HeldLifeStep, SetDying, `a hit the boss's game did not take` for a refused hit that does
  not kill), plain enemies (the write and grace path), our own parts (`a hit our boss's game did not take as a replay`).

**Every boss's forced phase.** "The copy takes the owner's state again" (Resync after our hit or event) and the action
stream put the owner's phase verbs into Barinade's copy at Phase2_St and Phase3_St in the same log with no crash. A
copy's phase move is the owner's move, and it can only be safe when the copy's parts are what the owner's game had
when it moved. A part deleted from outside, with no death of its own, is the one difference the copy cannot see. So
the rule above covers every boss with parts, not one phase gate: Barinade (jellyfish, arms), Morpha (tentacle),
Bongo Bongo (hands), Gohma (larvae), King Dodongo (babies), Twinrova (sisters), Phantom Ganon (painting riders),
Ganon, Big Octo, Meg's dummies, Flare Dancer. Bosses without parts (Volvagia, Dark Link's body) were not touched.

**Tests.** `objects_test` (rows 257/258: a refused part kill goes to its Life step once, with no second replay, and is
not deleted while its boss lives; with no boss here the grace delete still runs; a boss's own refused killing hit is
still not given). **Not proven in game:** two games, P2 owns Barinade and kills the jellyfish, the host's copy reaches
Phase4_St with no crash, and the host's log shows `boss part kills to its Life step 5` and no `1 deletes` after each.

**0.14.3 (row 865 and the old-kit rows 739, 761, 764, 776, 794: the same crash, register for register).** Two changes:
- In the game (patches-v4 0050, docs/hookshot.md "Jellyfish unstick guard"): the Unstick callback main+0x2637340 returns
  before the unbind when the actor it reaches has no ModelBind, whatever left it so.
- In the module: `Sync::BossesWithPartsDying` (the parts hold, `CoopBossNative::Table::SetPartsDying`) names a boss from
  the step its part's death is decided here (`death_due_at`: its life given to its own Life step, or its owner's dead
  remove written), not only once a later walk reads the part at 0. Run cf386d5d (kit 0.13.x, the full host log of the
  same crash): the last phase-2 jellyfish's death was read 5 lines before Barinade's copy took the owner's Phase3_St;
  the owner's next phase comes right behind its part's death, and the step between the decided death and the read 0
  let it in. Bounded as before (kPartDyingUs from the decision; kPartHoldSteps). Every boss with parts shares it
  (`IsBossPart`: Barinade's jellyfish and arms, Morpha's tentacle, Bongo Bongo's hands, Gohma's eggs and larvae, King
  Dodongo's babies, Twinrova's sisters, the mid-bosses' parts). Test: objects_test ("a boss is named from the step its
  part's death is decided here").

## Shooter probe: what wakes a kept bullet (row 286, log only, not a fix)

A copy of Twinrova plays the attack and no bullet comes. A boss's bullets are made once with the room and kept asleep; its **Shooter** component wakes, shoots and puts them back (read from the game's code, build e0f3ccfaf50065ae):

- main+0x2eb1ed0 prepare(shooter, params): +0 the u32 key (the shootable's), +0x14 the index or -1; returns the record index, below 0 when refused. Every way into the function that wakes the bullet's actor (main+0x2eb4c30) goes through it.
- main+0x2eb2a40 shoot(shooter, params): +0x1928 the key, +0x192c the index; returns a bool.
- main+0x2eb26b0 sleep(shooter, key, index); returns a bool.

Patch 0045 wraps the three (ids 28, 29, 30). With `LICHII_COOP_SHOOTER_PROBE=1` the module (`lichii/hook/coop_shooter_probe.{h,cpp}`) logs each call (`coop: shooterprobe: PREPARE`, `SHOOT`, `SLEEP`): the maker, owner or copy, the key's records and their bullets before and after, and the parameters' words; `HOLDS` lines say what each boss's shooter, and its bullets' shooters, hold whenever that changes (looked at five times a second); `COUNTS` each 10 s. It reads only: nothing is written, skipped or answered. Off otherwise. Nothing of it has been seen in the game yet.

When a prepare is refused, and what puts a record back unseen (row 2207, Barinade's beam 0xf9cc0b80):

- prepare takes a record only when its bullet sleeps (actor state 3 or 6), its state (+0xde) is 0 and nothing is asked of the actor (main+0x3036610). A sleep asked now ends in a later frame, so a prepare in the same frame is refused; the game's own Prepare node asks again each frame, and so does our caller now (`Table::AskAgain`, 1.5 s at most).
- main+0x2eb2850 (AI node OneShotPrapreShooterSleep, run when the attack is left: Barinade, Ganon, Ganondorf, Phantom Ganon, Koume, Kotake) puts back every prepared record without the wrapped sleep. The table looks at the records' states once a frame (`Table::Follow`): the owner lists it as a sleep, a copy prepares again what the owner still holds.
- a shot bullet that ends by itself (main+0x3036530) puts its record back with no sleep call, so the owner's list does not say it. A copy's ball can still fly then (state 2), and its record takes no prepare: Ganondorf's and Phantom Ganon's light ball (one record) was not made at the owner's next throw (row 2297). The owner's prepare of a record proves its last shot of it is over, so a copy whose prepare is refused puts its own old one to sleep first (`Table::EndOldShot`; main+0x2eb2760 takes a sleep in any state but 5).

## An enemy taken over from a dead player (2026-12-23, Iron Knuckle)

Seen in a two-game run: a player died to an Iron Knuckle, the other game took it over, it swung once at the dead
player's body and then stood in `Wait` for good. Its target slot 0 named no actor when it stopped (the log); that the
empty slot is why it stays there is likely, not proven. What the code does now, for every enemy:

- **The Game Over screen counts as dead** (`CoopMapPage::GameOverOpen`, `PlayerReading::game_over`): the status bit
  `dead` is set while the screen is opening, open or closing, whatever Life reads. The server's owner rules already
  refuse a dead player.
- **A new target after a hand-over** (`Table::OurFights`, `CoopBossAim::TakenWatch`): an enemy our game took over
  in a fight at most 60 s ago whose slot 0 names nobody it can fight for 3 s, with our Link up and within 20 m, gets
  our Link in slot 0 by the game's own set-from-actor call (main+0x88efe0), at most 3 times a loss. After 10 s with a good target it is left to its own AI.
  "Cannot fight" is dead, down, paused, in a menu or loading (`UnfightablePlayers`): an enemy taken over from a player
  who only paused turns to our Link too, on purpose. Steered bosses keep their own rule; the bosses of `kNotSteered` are left out.
- **A dead player's body is never a target for long** (seen in a second run: the knight struck the body for 44 s with
  the other player 4.5 m away, then stood in `Wait` when the dead player went on). For every enemy of ours that
  attacked in the last 30 s, also one that was ours all along: a slot 0 that names a player who cannot fight for 3 s
  gets our Link the same way, with no 60 s or 10 s limit and as often as it goes back to the body. After that an empty
  slot 0 (that player went on) counts as a loss too, at most 3 times, until it held a good target for 10 s. An enemy
  that never went at such a body keeps its own AI's rule for an empty slot.
- **One swing is one move**: a move asked again every frame with only a moved place replaces the place before it in the
  list of changes (`IsMovedRepeat`), for enemies and bosses alike.

- **The new target's place is followed** (third run: the knight was given our Link, was asked to walk and stood in `Wait`
  for 60 s with him 4 m away). The call used before put our Link's name in slot 0 but the place 0,0,0, and without the
  slot's follow bit (+0x12c bit 0) the game never renews it; his AI walks to and measures from that place. The call used
  now takes the place at once and follows the actor while the enemy senses him, as the game's own targets. The same call
  serves every steered boss's refill ([boss-multiplayer.md](boss-multiplayer.md), Refill).
- **Followed with a sense the enemy has** (fifth run: the knight took player 2 at once, then struck the floor where they
  had stood for 2 minutes). The follow bit renews the place only while the enemy's sense named in the call has the
  player. We named sense 1, sight; an Iron Knuckle has no sight (`UseSight` false in its `PerceptionReceiverParam`, as
  Lizalfos and Morpha), so its place was never renewed. For an enemy without sight the call now names sense 0, the system sense, which the knight's
  own brain searches with. An enemy with sight is still followed by sight, with the game's own options. One with no
  perception at all follows the player unseen. The log says `boss aim: refill: n s later its target's
  place is ..., m from the target itself` at 1, 5 and 15 s: near 0 m while the player moves means it follows. **Not yet
  proven in a game.**
- **It runs in every session, PvP or not** (fourth run: the knight struck the body for 2 minutes and then stood in
  `Wait`; no refill ran). The step that watches slot 0 (`CoopBoss::AimFrame`) was asked inside the caller that keeps
  the `_Pvp` bodies alive, and that caller does nothing until this game has seen a first `_Pvp` body. The new owner's
  game never had one (PvP went off before the other player's body was made), so nothing of the above ran there, and
  no boss steering either. It is now a caller of its own (`CoopCallerOrders::kBossAim`), added with the mover. The
  log says `boss aim: runs every frame from here on` once. The same gate held back the horse copies' lives (our hits
  on another player's free horse, which do not need PvP): they have their own caller too
  (`kHorseLives`).

Unit tests only; not yet seen in a game.

## Not known yet (for the in-game check)

1. Whether the force-set-matrix move into a room of the same scene loads that room's walls and floor, or Link falls through (the dungeon may stream rooms by `DungeonRoomIndex`). If he falls, the fallback is the scene change, which needs an event running.
2. Whether the room circles match the walls.
3. Whether the force skip of a boss intro leaves the boss in its fight state (the graphs use it for going back to the title).
4. Whether a moved player's game starts the intro itself, and whether the outro is the first event after the fight (an event in the fight is now checked against the boss's life, step 4; whether the remake removes or zeroes a dead boss actor is not checked).
5. Whether a boss door's own event (the boss key, the door opening) counts as the intro: it starts before Link is inside the circle, so it should not.

## King Dodongo rolls forever in the lava pit (tracker row 325, GitHub #325, 0.11.11)

**Seen.** IlJokeslI, 0.11.11: King Dodongo stuck rolling mid-arena, the fight could not go on. Reproduced in
kd-roll-hold-325 (runs 20261123-035842, -043946): KD in `Rolling_Loop` with his place frozen inside the centre lava
pit (y 72.53, the arena floor 73.4), `ours held 'Rolling_Loop' ... (1/2/3 of 3)` and still rolling.

**Why (root cause).** A forced hand-over mid-move started the move over (row 178) also when it was no attack. Run
-043946: his turn after a roll (verb 104), started over, became a new roll in his old facing that took him along the
far wall; his walk (verb 1), started over, ended at once at mid-wall; from there his fire and his roll aimed at Link
went across the pit, and a roll inside the pit never reaches its end (no wall to hit; the row 149 re-choice does not
end it). With one game in the session (kd-pit-solo-325, run -051747) every roll followed the walls and ended (18 of
18). Row 178's start-over is needed for an attack (Phantom Ganon's rush, else lost); a walk or a turn is the AI's own
placing between attacks and started over from where the copy stands it leaves the boss's own cycle.

**Now** (module only, `CoopBossNative::PlanMadeOurs`). Made ours mid-move in a move that is no attack (its game's
`addr::IsAttack`, read): its own AI goes on if it asked that move itself, else its brain chooses again (row 149's
forced brain verb), nothing started over. Log: `made ours mid-move (verb V, no attack): its AI chooses again from its
body, nothing started over (row 325)`. An attack, or an unread one, starts over as before.

**Cases sharing the cause.** One rule for every boss and mid-boss on the native table (Gohma, King Dodongo,
Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova, Ganondorf, Ganon and the mid-bosses): any move
whose action verb is no attack in the new owner's game, e.g. KD's walk (verb 1) and after-roll turn (verb 104), and a
reaction's tail such as Phantom Ganon's Run (verb 40) after SmallDamage (the same start-over left him running,
runs 20261120-180245/-184021; the attack-sequence bit already keeps most of it an attack). Not changed: attacks
(row 178), an unread attack bit, the row 169 own-stun time. Solo or co-op idle: nothing handed over, nothing changed.

**Tests.** `boss_native_test` (row 325: PlanMadeOurs cases; a copy made ours in a turn with its own AI elsewhere gets
a brain re-choice, mid-attack still the start-over). **Not proven in game.** Check: kd-roll-hold-325 again: no
`made ours mid-move: its move (slot 0 verb 1|104) starts over`, the row 325 line instead; KD's y stays 73.2-73.5
(no `diag 325` / roll centre at y 75.03) and every roll ends; screenshots on both games.

## Blackboard move state: a boss made ours goes on from its old owner's state (tracker row 149, 0.12.0)

**Seen.** Geno, 0.11.12 (2026-11-24): "Dodongo dragon boss bugged out on us and kept rolling in the lava". Row 325's
fix is in 0.11.12, so it was not the cause. Reproduced before in kd-roll-hold-325, run 20261123-043946: player B last
owned King Dodongo at corner (9.2, -48); A then rolled him to (38, -48.2); B, made his owner again, rolled him from
(33.59, -48.26) in direction (-0.64, -0.77), exactly the line to corner (9.2, -77.6), B's own next corner from when
it last owned him, straight into the pit, and held there for good. With one game (run -051747) 18 of 18 rolls go
wall, corner, wall and end.

**Why (root cause).** King Dodongo's roll does not follow the walls by itself. It rolls straight to a corner number
kept in his AI blackboard (pack `Enemy_DungeonBoss_Dodongo`, `AI/DungeonBossDodongo.action.spinattack.module.ainb`:
`QueryDungeonBossDodongoSelectNextCornerNumber`, `QueryDungeonBossDodongoGetCornerPosFromNumber`,
`OneShotTargetSetFromPosAndRot`; keys `DungeonBossDodongo_CurrentTargetCornerNum`, an s32 from 0 to 3, and
`DungeonBossDodongo_IsReverse`, the way round). A blackboard is each game's own. The native boss sync carried his
verbs and the mover his place, never that number: a copy counts corners by itself, apart from the owner's, and the
game made his owner rolls to its own stale corner from wherever he stands. Across the pit no wall ends the roll.

**Now** (`lichii/hook/coop_brain_state.h`, module only, no game patch). The move state goes with the boss:

- the owner's game reads the carried keys of its boss each frame and sends them in the boss's samples (object
  component 25 `brain`, [protocol.md](protocol.md)); the server keeps them with the boss's last state and gives
  them to a new owner in `HANDOVER_STATE`;
- a copy keeps the owner's last values, and its own AI's writes of them are put back to the owner's (below, "A copy
  never runs ahead of its owner");
- a game made the owner puts them into its own blackboard through the game's own setters (main+0x264f170 for an
  s32, main+0xd6cb40 for a bool: found by name, a locked key left alone, the change counted), called on the game's
  calc thread by a caller that runs before the boss table's (`kBrainState` 43 before `kBossTable` 45), so they are in
  before its brain chooses or a move starts over. Until they are in, its samples carry the old owner's values, never
  its stale own. A hand-over state that comes after the owner news goes in the same way.

Log: `<boss>: blackboard: ours now: player N's move state is put in first`, `put in: <key>=<value>, ...`,
`its old owner's move state is ours: P put in, S the same`. An owner on an older build sends none: `no move state
came from its old owner: our own stays`, as before.

**Cases sharing the cause** (move state in the per-game blackboard; every boss's table read from its pack's
`BlackboardParamTable`; carried: counters, indexes, the way round, a phase, a forced next move; not carried: the
one-frame triggers a boss's actions raise from its own contacts, what follows from its place or animation, actor and
perception ids):

| Boss | Carried keys |
|---|---|
| King Dodongo | `CurrentTargetCornerNum`, `IsReverse`, `IsAfterRollingSpawn`; `IsInvincible` (his guard) on a copy only, never put in at a hand-over (fix-king-dodongo-roll-hits-0152) |
| Volvagia | `BattleState`, `ContinuousGroundActionNum`, `HoldingAppearHoleIndex`, `ForceSkyAttackType`, `IsTurnLeft`, `IsActFirstSkyAttack`, `IsInfinitySkyAttack`, `IsAppearFromCenter`, `IsOnceAppearSign`, `IsActFallRockOnce` |
| Gohma | `EggIndex`, `GroundModeEnterLife`, `IsForceLandBattle`, `IsForceClimb`, `IsForceCeilingBattle`, `IsClimbFromOutside`, `IsJumpOffImmediately`, `IsStartSpawnEgg`, `IsLeaveMove`, `IsFinishClimb` (all `DungeonBossGohma_`) |
| Phantom Ganon | `Ganondorf_Common_ShootLioghtBallIndex`, `_CurrentDarknessAuraType`, `_IsCompletedFirstRally`, `_IsFirstAttackSecondHalfBattle`, `_IsDoFirstAttackAfterForceSpecialAttack`, `_IsForceSpecialAttack`, `DamageCountInLandBattle`, `IsFlyingBattleEnv`, `IsEstablishDisappear` (the sky or ground battle he is in, his ground fight's vanish; design-boss-sync-adult1 P6) |
| Ganondorf | the same `Ganondorf_Common_` keys, his own `ShootLioghtBallIndex`, `FinalPhaseAttackActionNum`, `UseForceSpecialAttack`, `IsFinalPhaseStart`, `IsUnlockedBasicAttack` |
| Morpha | `CheapCount`, `NextTentacleAttack`, `NowTentacleAttack`, `IsHalfPhase`, `IsHalfPhaseStart`, `IsHalfPhaseStartExecuted`, `IsFirstAttackExeced`, `IsSlamCleared`, `IsSpinCleared` |
| Bongo Bongo | `ForceAttackCommand`, `IsForceRightHand`, `IsForceLeftHand`, `IsForceWait`, `LeftHandState`, `RightHandState` (the order each hand got last; design-boss-sync-adult2 P1); on a copy only (see "Guards" below): `IsWeakpointEnable`, `IsDownGlassTruth`, the hands' `IsInvincibleEnable` and `IsHideModel` |
| Big Octo | on a copy only: `Enemy_MiddleBoss_IsWeakPointOpen` |
| Twinrova | `Twinrova_SameElementBulletContinuityNum`, `Twinrova_PrevElement` (her element streak: shots of one element in a row and the last element; design-boss-sync-adult2 P2) |
| Ganon | `CurrentSequenceType`, `FinalRushCurrentHitNum`, `LifeAtChanceWaitStart`, the three weak points' life and broken flags, `IsForbidChargeAttack`, `CanRushAttack` |
| Barinade | `CurrentFormType`, `CurrentJellyfishActionType`, `IsBeamAttackAfterChanceTime`, `IsKnockBackAfterChanceTime` (not `RemainArmCount`: no AI writer, the game's own arm code counts it in every game) |

Twinrova's battle state is already carried as her manager's orders (row 222). The component is generic (sync step
S2): a value names its key by the Murmur3 hash of the blackboard key's name, with its type, so any actor's keys can be
listed in `kKeys` (actor name, key name, kind) and a build that does not carry a key passes it over: the table can
grow, or be generated from the packs, without a protocol change. Listed today: the bosses below, hand-judged. Solo or co-op idle: no boss is listed, nothing is
read or written.

**Tests.** `brain_state_test` (the table; the plan; the owner's read; King Dodongo made ours takes corner and way
round in the frame of the hand-over, through the setters, by the blackboard's own name pointers; a late hand-over
state; an older owner; a locked key; a call not made; no blackboard; a new game), `codec_test` (component 25, also
in `HANDOVER_STATE`). **Not proven in game.** Check: kd-roll-hold-325 again: after every hand-over the
`blackboard: ... put in` or `the same` line, every roll ends at a wall, King Dodongo's y stays 73.2 to 73.5, no
`held 'Rolling_Loop'`; screenshots on both games. Not known: whether a roll started over mid-leg (a forced hand-over
during the roll) goes to the corner it was heading for or to the one after it; the other bosses' keys are carried
by the same rule and were not each seen in a hand-over.

**A resumed move chosen from the stale state (KD proof r2 round 3, run 20261125-080748).** B's Link died in the lava
and B's game reloaded: a fresh King Dodongo with its own blackboard. B's stun made B his owner between moves (its own
walk, verb 1): the boss table's plan was *resume* (its own AI goes on, nothing asked again), and only after that the
old owner's corner went in (`put in: CurrentTargetCornerNum=3`, 1 put in). The walk went on to the corner its AI had
chosen as a copy from its own stale value: straight across the lava pit (his fire from 30.05 76.16 -61.66; every
other fire in the run and in the solo reference is at a wall, x 9.2 or z -77.6). A, made owner again in the pit,
fired and rolled from there (roll centre y 75.03) and was held 3 x 25 s. **Now:** a boss resumed on a hand-over
whose move state then differs (any key put in, `CoopBrainState::Table::TakeChanged`) chooses again
(`CoopBossNative::Table::StateChanged`: its brain verb set again, as row 325's re-choice) within `kStartSteps` of the
hand-over. Log: `<boss>: its old owner's move state differed from ours: the move its AI goes on with was chosen
from our stale state, its AI chooses again (row 149)`. Every boss with carried keys, every resume; a start-over
(attack) and a re-choice already decide after the values. Tests: `boss_native_test` (row 149 resumed then
differed), `brain_state_test` (a hand-over that changed a value names its boss once).

## A copy never runs ahead of its owner (rows 222, 286 Twinrova, 287 Phantom Ganon, 0.12.1)

**Seen.** "The sisters stay in an attack animation, the fight never ends" (222), "the others do not see the witches'
attacks" (286), "Phantom Ganon unplayable" (287): a boss copy that runs part of the fight by itself. Four rules keep a
copy behind its owner: (1) a copy starts no fight event of its own before the owner's, (2) its life is held at 1 until
the owner's death, (3) it does not delete itself while the owner still runs it, (4) its blackboard is the owner's.

**Checked, rule by rule (code read, base integrate-0121 7fb0ee35c).**
1. Events: held. A copy's brain verb changes are skipped and the owner's put in, and its own changes run only in its
   own time (our event, our own hit, a new mid-boss's start, its death: `OwnTime`). Twinrova's merge
   (`SageOfSpirit_BossChange`, in Koume's and Kotake's packs) is asked by a dying sister's own death flow; a copy sister
   dies only after the owner's sister did (rule 2), and the merge is then shared as a mid-fight scene (the table in
   `coop_boss_scenes.cpp`). The boss deaths are shared the same way, with one death cutscene per game.
2. Life: held (`HeldLifeStep`, "One boss death for everyone"): released only by the owner's life 0 or its dead remove.
3. Self-delete: not changed. Patch 0007 sees a delete only after the game took it and cannot refuse one, so a guard
   would need a new game patch. The deletes known for these bosses follow a death (the merge removes the dead
   sisters), which rule 2 keeps behind the owner's. A body deleted with life left reads as removed alive, never as a
   death (`BossAliveKept`). Not proven: that no boss AI deletes a live copy by itself.
4. Blackboard: **missing until now.** A copy kept the owner's values only to put them in at a hand-over. Meanwhile its
   own AI read and wrote its own blackboard inside the owner's moves: Phantom Ganon's light ball count and forced
   special attack, his hits taken on the ground, King Dodongo's corner, Volvagia's hole and battle state, and so on
   (the carried keys above). So a copy chose other sub-moves than its owner within the same move.

**Now** (`CoopBrainState::CopyPlan`, `Table::Step`, module only, no patch, no protocol change). A copy puts its own
writes back: every carried s32 or bool key whose value differs from the owner's newest for `kCopyBackFrames` (6)
frames is set back to the owner's value through the same game setters a hand-over uses. The frames let the owner's
next samples (50 ms apart) bring the same change first, so there is no tug of war. Not put back: the CCT move state
and the roll target place (the copy's body follows the owner's motion), a key either side did not read, a key the
game refuses (locked: asked again only when the owner's values change), and anything while the copy runs its own
changes (`Member::runs_own`, from `CoopBossNative::Table::CopiesRunningOwn`). A copy still sends nothing; made ours,
the hand-over's plan goes on as before. Log, once per boss and key: `<boss>: blackboard: a copy: its own AI's write of
key <name> (0x...) put back to its owner's value` (a refused key: `... left alone: a locked key`); a watched key
(`kCopyWatchKeys`: Volvagia's `HoldingAppearHoleIndex`) every time, numbered, with `own <a> -> owner's <b> (frame <f>)`
and a `(lag: cancels #n ...)` or `(catch-up: ...)` tag; when the boss is no longer listed (or a new game), one line per
key: `<boss>: copy key <name> (0x...): N put back[, L lag pairs, C catch-ups, U uncancelled], M refused` (design
boss-sync-adult1 r7-r9). Counts `copy_back`, `copy_refused`, `per_key`.

**Every case with the same cause.** Every boss with carried keys (the table above: King Dodongo, Volvagia, Gohma,
Phantom Ganon, Ganondorf, Morpha, Bongo Bongo, Ganon, Barinade), 2 to 4 players (each copy follows its own owner),
late join and reconnect (no put-back until the owner's values came), every hand-over (the role change drops a copy's
put-back). Twinrova's sisters carry no blackboard keys: their battle state is the manager's orders (row 222).
One flag of theirs is cleared, never carried: `DungeonBossKotake_IsStateChangeLockedByAnime` (`kLockKeys`). Their
manager counts down to its next order only while neither has it set; a sister made ours in the middle of the move that
set it never ran that move's end, so no order came and she never attacked again. Cleared when she is made ours and
chooses again, and by the net in `coop_boss_sisters.h` (our manager silent for 25 s: both choose again, at most three
times until its next order).
Solo or co-op idle: no boss is listed, nothing is read or written.

**Fight line (design-boss-sync-adult2 P0).** Every 2 s (`kFightLineUs`) each walked boss with a carried key or a
watched key in its blackboard logs one line, owner and copy alike: `coop: bosses: fight: <actor> <owner|copy>
p<owner>: rows <key>=<value>...; watch <key>=<value>...; back <key>=<count>...`. `rows` are its carried keys as its
game holds them now, `watch` the keys of `kWatchKeys` (read only, never sent or put back: Bongo Bongo's forced
model, his hands' action state and shield effect, Twinrova's moves and utility keys, Ganondorf's floor requests, Ganon's
middle demo), `back` how often each row was put back on this copy since it was first walked. Diff two players' logs
with `tools/boss_keys_diff.py <log A> <log B>`: keys that differ and each row's put-back rate; a row put back more
than once a second in a fight leaves the carried keys (not a guard of `kGuards`: it is set at every frame's start, and
its count says how often the copy's own AI wrote another value). Tested in `brain_state_test.cpp` (design-boss-sync-adult2).

**Tests.** `brain_state_test` (boss-copy-sync cases: the plan's kinds and frames; the copy's writes go back through the
setters, again after its own AI moves them, not when the owner's own change comes; nothing before the owner's values,
while it runs its own, or for a locked key; nothing once made ours). **Not proven in game.**

## Guards: a copy opens and closes with its owner's boss (fix-boss-guards-follow-owner-0152)

**Why (root cause).** A boss's weak point is a key in its blackboard that one of its moves opens and closes. A copy's own
AI does not run that move as the owner's does (it starts late, or picks another branch), so the copy lay open on the
screen and refused its player's hits. Seen for King Dodongo; the others are from their AI modules, not seen in a log.

**Now** (`CoopBrainState::kGuards`, `Table::FollowGuards`). The guard's value goes with the owner's other keys. A copy has
it at every frame's start, before its AI reads it, so its AI's own writes cannot take turns with it and flicker. It is
never put in at a hand-over: only the move that opened it closes it. The new owner's game puts it at rest instead
(`GuardCloses`, `PutAfter`), after the stun if our own hit made that stun. The rest goes in before a move of ours starts
in that frame, so what the move writes once at its start (a hand's shield) stays. A hand whose own AI goes on in its move
keeps its guards (`GuardKeptByMove`): that move wrote them once and puts them back itself. King Dodongo keeps the put-back after 6 frames.

| Boss | Key | Who opens it | Can a copy miss it |
|---|---|---|---|
| Bongo Bongo | `IsWeakpointEnable` | his fight sequence (both hands down), frozen, his small hit | yes: carried |
| Bongo Bongo | `IsDownGlassTruth` (his look while down) | his small hit | yes: carried |
| Bongo Bongo | `IsForceModelVisible` | his death, for good | no: a copy that dies runs it |
| his hands | `IsInvincibleEnable` (shield and its glow), `IsHideModel` | clench, crush, punch, the way home; hiding | yes: carried |
| Big Octo | `IsWeakPointOpen` | the boomerang's stun | yes: carried |
| King Dodongo | `IsInvincible` | his inhale, the bomb's blast | yes: carried before |
| Ganon | the hands' and head's `IsEnable...WeakPoint` | worked out every frame from carried keys or a held animation event | no |
| Gohma | `IsEnabledGuard` | a held animation event | no |
| Iron Knuckle | `HasArmor` | lost once, for good | carried and handed over |
| Dark Link | `IsEnabledArmor` | his brain, every frame | no |

Barinade, Phantom Ganon, Volvagia, Morpha, Twinrova, Ganondorf, Flare Dancer, Meg, Dead Hand and the Lizalfos have no
such key. The blackboard's own lock is not used: the AI's write node remembers a key it met locked and never writes it
again. **Not proven:** whether his AI reads the weak point before or after its fight sequence writes it; the fight line's
`back` count shows how often the copy wrote another value. Tests: `brain_state_test`, `boss_native_test`.

## King Dodongo handed over mid-roll rolls on to his old owner's target (tracker row 361, 0.12.1)

**Seen.** meeshmouse, 3 players: King Dodongo stuck rolling in the lava pit, never came out; all three reloaded. No logs.

**Why (root cause, read).** His roll (`AI/DungeonBossDodongo.action.spinattack.module.ainb`) rolls straight to the
place its `OneShotTargetSetFromPosAndRot` node (main+0x891a00) puts in his Target slot 1 at a leg's start
(`TargetSlot` 1, `TargetPos` = `QueryDungeonBossDodongoGetCornerPosFromNumber` of `CurrentTargetCornerNum`; then
`ExecuteBlackboardSetS32` sets `CurrentTargetCornerNum` to the next corner) and ends only where his body hits a wall
(`QueryPhysicsCctCheckWallHit`). That place is his owner's game's alone: row 149 carries the corner number, which by
then names the corner after the one the leg is heading for. A game made his owner mid-roll (its old owner downed,
dead, loading after a lava void-out, paused, in a cutscene or gone) chose again from mid-arena (row 325's re-choice):
its roll aimed from there and could cross the pit, where no wall ends it. The answer to row 149's open question
(a roll started over mid-leg) is: to the corner after the one it was heading for, so a start-over is no fix either.

**Now.**
- Server (`Session::keeps_roll`): a rolling boss stays with a downed or dead owner whose game still rolls him, until
  the roll ends (at most `boss_roll_hold_max_us`, 15 s) ([boss-multiplayer.md](boss-multiplayer.md)). Loading,
  paused, own-cutscene and gone owners hand him over at once.
- Hook, move state (`coop_brain_state.h`): his Target slot 1 place goes with him as three carried values
  (`Coop_RollTargetPosX/Y/Z`, float bits, read only while the slot holds a place: flags +0x120 bit 1). A game made
  his owner writes them into its own slot 1 (+0xe0) in the frame of the hand-over, before the boss table's caller;
  a slot that holds no place is never turned on. Counted in `put` and `targets`; the place alone asks no re-choice.
- Hook, boss table (`PlanMadeOurs`, `MadeOurs::roll_on`, `RollsOnToItsWall`): made ours mid-roll (his animation
  `Rolling*`, the owner's move put in) nothing is chosen again or started over: his roll goes on to that place and
  ends at its wall; the next leg goes on from the carried corner. Log: `<boss>: made ours mid-roll ('<anim>', verb
  N): its roll goes on to its old owner's target place, nothing chosen again (row 361)`; count
  `made_ours_mid_roll`. Row 149's stall check (3 re-choices of a held move) still frees a roll that does not end.

**Tests.** `session_test` (row 361), `brain_state_test` (row 361: the owner sends the place, a copy made ours has it
in its slot, a slot with no place is left alone), `boss_native_test` (row 361: the plan, the roll goes on with no
call, a later move-state change asks nothing). **Not proven in game**: that the Target layout (reports/native-bosses.md)
and slot 1 are right in this build, that his own spinattack module, running in the copy, goes on as ours with the
written place. Check: 3 players at King Dodongo; the owner quits or voids out in the lava mid-roll: on the others'
screens he rolls on to the wall, the log shows `made ours mid-roll ... (row 361)` and `blackboard: put in:
...Coop_RollTargetPos...`, no roll into the pit.

## A non-owner's hit reaches the owner with its weapon (fix-king-dodongo-roll-hits-0152)

**Seen.** Phantom Ganon, a two-game test: a non-owner's arrows "show damage but do not stun him". In the owner's game four
of five replayed arrows took life with no `SmallDamage`; the owner's own arrow made it at once.

**Why (code and logs).** A walk tells a hit by the record the Life step took (Life+0x1b20) but read its words from the
waiting record (Life+0x240), which the game resets after the take (no attacker, strength 0x03010000). Sent like that,
`ReplayStrength` fills in a plain slash: the arrow's weapon kind (6) and a finisher's strength were lost.

**Now.** `CoopHitReplay::TakenRecord`: the words come from the step's own copy. Every enemy, both ways (DAMAGE and the
owner's samples). Tests: `hit_replay_test`. **Not proven in game**; that his riding reaction asks for the weapon kind is
read from this difference, not from its table. Open: the attacker is still read from the waiting record, so a hit that
takes no life and is read after the reset is not known as ours ("guess E" in the log).

## King Dodongo: a second corner after his roll, and a stun only his owner can hit (fix-king-dodongo-roll-hits-0152)

**Seen.** Owner's two-game test of a 0.15.2 build: near the end he rolled in the middle of the arena for good; and in
every stun only the player who owned him could hurt him.

**Why, the roll (logs and module).** His spinattack module is a sequence: legs, `Rolling_End`, the next corner's choice,
`Rolling_End_Turn`. He was handed over in `Rolling_End_Turn`: the next corner was chosen and carried. Row 361's plan let
the new owner's own module go on; it was still before its `Rolling_End` and chose a corner once more. He stood at
corner 1 with corner 3 as his next, the diagonal over the lava pit, where no wall ends a roll.

**Why, the hits (logs and module).** His utility root holds ExecuteInvincible while `DungeonBossDodongo_IsInvincible` is
true. In a bomb's stun one animation event of `BombEat` clears it, at the blast. A copy starts that interrupt only from
its owner's hit, after the blast, so it never saw the event and lay `Down` closed (4 of 4 stuns in the log).

**Now.** Made ours in the turn after a roll (`RollIsDone`, by what we show or his old owner's newest animation), his AI
chooses again instead of going on; once his next move plays, the carried corner and its place are put in once more (a leg
of our own module that the re-choice ended chooses a corner too). Mid-roll stays row 361's. A copy's guard follows its
owner's, open and closed. Made ours outside his inhale he is closed (`KingGuardCloses`, `TakeBoardPuts`, `PutAfter`),
also when the session ends: nothing else would close him. Made ours by our own hit in his stun, our own interrupt runs
on (row 169): he stays open and is closed when that stun is over. Solo: no copy and no hand-over, nothing changed.

**Tests.** `boss_native_test`, `brain_state_test` (fix-king-dodongo-roll-hits-0152). **Not proven in game.** Open: a
session that ends in that turn puts no corner in again.

## A late arrival is no owner while its copy runs its own event (Arc, Dodongo's Cavern, 0.13.0)

**Seen.** Arc, two players over the internet (version not stated, likely 0.12.0): King Dodongo sometimes kept
rolling in the centre for good, and a boss fight begun while one player came in earlier than the other went out of
sync. No logs.

**The roll.** King Dodongo's roll downs Links; in 0.12.0 a downed owner gave him up mid-roll, and the new owner's AI
chose again from mid-arena, so its roll could cross the lava pit, where no wall ends it. That is row 361 (above),
fixed in 0.13.0 (the roll held with a downed owner until its end, the roll target carried at a hand-over). Not in
0.12.0, so it fits this report.

**Why the late start went out of sync (root cause, read in the code).** A late arrival walks in through the door;
its own game makes the boss (the appear setting) and plays the intro, which is skipped at once to follow the fight.
While that event runs, and `kAfterEventSteps` (2 s) after it, its copy runs its own (`Table::SetEvent`, `OwnTime`):
its body is the event's (King Dodongo at his appear place, the intro's end in his own AI), and the objects layer puts
none of the owner's place on it. But the game said it was ready to own the boss the tick its event fell
(`Sync::InIntro` needs an event running; seen in piscesgamer97's 0.11.9 log: `ready to own the boss` before `intro
ended (skipped to follow the others)`). A hand-over in that time (a turn at the owner's attack end, the near rule, a
chase) made the copy ours in its own time, and `PlanMadeOurs` runs only out of it (`!OwnTime`): nothing of the
owner's move or place was taken, and the fight went on from the event's place on every screen.

**Now** (module only). `CoopBossNative::Table::CopyInOwnEvent(bodies)`: a copy of the room's boss runs its own
because of our event (the event, or `Entry::event_until`, `kAfterEventSteps` after it). The readiness step
(`coop_boss_game.cpp`) then says not ready (`object_presence::unready`), so the server's turn, near, hitter, chase
and ready rules skip this game until its copy takes the owner's state again; only when no other game is left does
it get the boss (as before). Log: `not ready to own the boss: our copy of it runs our event`.

**Cases sharing the cause.** Every boss in the room table (Gohma, King Dodongo, Barinade, Phantom Ganon, Volvagia,
Morpha, Bongo Bongo, Twinrova): one reading. A late arrival's own intro (this report); a session joiner, or a player
back from a Game Over or a reload, entering the room mid-fight; any event of ours mid-fight with a copy boss (an
item get, Navi): the copy runs its own then, and is no owner. Not changed: our own boss in our event (the server's
cutscene rule, 3 s), a copy in our own hit's reaction (the stunner's hand-over stays), a copy's death. Ganondorf,
Ganon and the mid-bosses: the next section. Solo or
co-op idle: no copy, nothing changes.

**Tests.** `boss_native_test` ("a copy in our event is named, so our game is not ready to own it"). **Not proven
in game.**

## Ganondorf goes to the player who watches his intro (0.15.2)

**Seen.** Lane run of 2026-12-24, two games. One player fights Ganondorf, the second comes in and watches his intro
(166 s). The host gives him to the second player ("a copy chased its own player"), and in the first player's game he
comes down to the floor (height 171 instead of 174) and stands there until the intro is over.

**Why (root cause).** The second game's log says `our event: the copy runs its own` before the hand-over, so it knew
that its Ganondorf was the intro's. But the readiness step asked `CopyInOwnEvent` only for a boss with a room in
`kRooms`. Ganondorf, Ganon and every mid-boss have none, so their game was always ready, and the intro's boss
"chasing" the watcher's own Link counted as a chase. The same logs show Flare Dancer's copy running our event.

**Now** (module only). `CoopBossNative::Table::CopiesInOwnEvent` names, by actor, the copies that run our event (and
`kAfterEventSteps` after it). `Sync::SetUnreadyActors` lists each boss and mid-boss of them as `unready`, in every
scene. The server then leaves it with the game in the fight, by the same rules as for the other bosses. If no other
game is left, the watcher gets it, as before. By actor, not by name: two Lizalfos share a name and may have two owners.

**Cases.** Ganondorf, Ganon (his stage change too), every `Enemy_MiddleBoss_*` (Flare Dancer, Big Octo, Meg, Lizalfos,
Stalfos, Nabooru's Iron Knuckle and others) and Dead Hand, in an intro or any other event of ours. The eight bosses
with a room had this already. Not changed: the mirror Dark Link (each game's own; with the mirror off he is as the
others); Dead Hand while one of his hands holds our Link (the grab rule, row 232, gives him to that game, and never to
an unready one); a boss's parts; plain enemies (the Iron Knuckles that are no mid-boss too). An owner that is itself in the
intro is not called unready: these have no "intro played" reading, so a player still outside would count as ready and
get the boss. The server's 3 s cutscene rule can move the boss to a player in no cutscene, but only early in the intro:
it skips a boss that plays an event animation (`owner_in_own_cutscene`). In the lane run it worked once, soon after the
event began; in the other three intros the watcher kept him to the end of the 167 s. Solo or co-op idle: no copy,
nothing changes.

**Open.** The owner is far into the intro when another player is ready to fight: the boss stays with the owner until
the intro ends. This fix only stops the hand-over to a watcher.

**Tests.** `objects_test` ("fix-ganondorf-intro-owner-0153"), `boss_native_test` (the dodongo-roll-0131 case, by actor).

**In the game** (two-game run of 2026-12-24). Ganondorf: the guest watched the whole intro (2 min 45 s); he stayed the
host's in all 35 readings, in the air and attacking, and afterwards both games had him at the same place. Flare Dancer,
with an event started by a test command in the guest's game: he stayed the host's in all 8 readings (about 40 s), by
the logs and readings only, no picture has him in view during the event. **Not shown:** the host watching while the
guest fights; Ganon, Dead Hand and the other mid-bosses.

## Gohma stuck on the ceiling: only her owner's Link could start her fight (tracker row 303, 0.13.0)

**Seen.** Owner, 0.12.0: "There are still bugs with bosses like gohma getting stuck." The lane logs had it since
11-20 (lane1 hs-gohma-downed 20261120-085401, A her owner, B under her): `Enemy_DungeonBoss_Gohma: ours held
'Pre_Battle_Ceiling_Wait' (brain 8, action 65, life 21) 25 s with no hit: stuck, its AI chooses again` 3 of 3, then the
same at life 1, and B's hits refused (`its game takes no hit now`, she is invincible in that wait).

**Why (root cause).** Before her fight Queen Gohma waits on the ceiling (`Pre_Battle_Ceiling_Wait`, `_Turn`, `_Find`):
her brain root (`Enemy_DungeonBoss_Gohma.brain.root.ainb`: `EnemyCommmon.PerceptionTargetSearchAndSet`,
`BossCommon.StartEvent` with `PreBattle`) turns her to the Link her own game perceives and drops her for it. That AI
runs in her owner's game only (native boss sync), so it starts the fight only for the owner's Link. A player who is
not her owner stood under her and looked up at a copy that never came down. Nothing moved her: the hook's ceiling
claim (issue 35) read only a plain enemy's `CeilingWait`, and the server hears a copy's claim (a chase) only out of a
fight, while her owner's samples keep her in one. The stall re-choices (row 149) choose the same wait again: correct
for her AI, which still perceives nobody.

**Now.**
- Hook (`CoopObjects::WaitsOnCeilingForLink`): a boss copy whose owner's last sample plays `Pre_Battle_Ceiling_*`
  (not her `Sleep`), with our Link under it (`UnderCeilingEnemy`: 4 m across, up to 30 m below), is claimed
  (targeting), as a ceiling Skulltula is.
- Server (`Session::pre_battle`, before the unready, turns and near rules): a boss whose owner's last state is a
  pre-battle wait (`anim::IsPreBattle`, life above 0) goes to the player whose copy claims it, held
  `handover_chased_us`, also to a game whose own intro has not played (`chased_by` with_unready; see "Gohma never
  starts" below). Log `hand-over: ... its pre-battle wait: another player found it (row 303)`, stat
  `boss_to_finder`. Her owner under her finds her itself (no claim: it owns her).
- Solo or co-op idle: no copies, no claim, nothing changes.

**Every boss swept.** The other bosses start their fight from their room's arrival event in each game (King Dodongo,
Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova, Ganondorf, Ganon: `kRooms` intro events), and
`anim::IsPreBattle` names only Gohma's waits; none waits for a Link of its owner's game to find it. Gohma's own ceiling
moves later in the fight (`CeilingMove`, `CeilingServiceWait`) drop on her owner's Link in turn (boss turns): not this
rule.

**Tests.** `session_test` (row 303: asked over in a fight before `boss_stall_us`; none for a fight move, at life 0, or
to an unready finder), `objects_test` (row 303: the names; under her, 6 m across, ours already). In game:
`tools/autotest/ingame/test_boss_stuck.py` (B, not her owner, looks up under her: she must leave the ceiling within the
solo trigger's wait; then the fight, both world lists every second, the kill and her death in both).

## Gohma never starts: every finder refused as unready (design-boss-softlocks-0144 4a)

**What was seen.** Players look up at her and nothing happens; only her owner's look-up starts her (0.14.3 testers,
2 to 5+ players).

**Why.** A game is `unready` until it has played `Dm_Deku_BossIn` (`Readiness::Step`), and that intro is the very
scene her look-up starts. Before the first look-up every game is unready, so row 303's `chased_by` (which skipped every
unready game, boss-copy-b) refused every finder. Log: 'not ready to own the boss: its intro is not played here
(Dm_Deku_BossIn)' on entering, 'ready' only after the intro; the host's fight line says 'finder 0'.

**Now (server, `Session::run_ownership`).**
- Row 303 only (she is in her pre-battle wait, her fight not begun) takes an unready finder (`chased_by(..., true)`).
  She waits in her owner's game too, so nothing is lost; boss-copy-b's reason (a fight already running) does not hold.
  Every other use of `chased_by` (the out-of-fight chase) keeps the check.
- Row 303 now runs above the unready rule ("its owner's game has not begun the fight"), and remembers its finder
  (`Object::finder`). While she is the finder's and its game is unready (its intro playing), that rule, and every rule
  below it (near, chase), leaves her there, at most `boss_finder_intro_us` (30 s; stat `boss_kept_for_finder`). Without
  this a ready game got her back on the next tick. An unfit finder (loading, dead, paused) still gives her on.
- Tested: `session_test` "design-boss-softlocks-0144 4a" (all unready / owner ready: handed to the finder once, kept
  through C01 with a nearer ready player; nobody claims: stays; an intro past 30 s: to the ready game) and row 303's
  refusal case (an unready claimer while her fight runs: refused as before).
- Not proven in game: that a copy's find fires in a real game. Lines: 'our game's own AI found our Link while its
  owner's waits on the ceiling', then on the host 'hand-over: ... its pre-battle wait: another player found it (row 303)'.

## Gohma's intro taken mid-way: nobody's fight began (issue 150, lane-2 NEXT2-47)

**What was seen.** Two games, B owns Gohma. B's Link found her on the ceiling and B's game played her intro
(`C01`..`C03` of `Dm_Deku_BossIn`). Her ceiling wait had stalled before (row 149), so the server held no fight lock, and
A's copy, whose own AI had found A's Link, claimed her: the out-of-fight chase rule (`a copy chased its own player`)
asked her over to A in the middle of B's intro. A's game had played no intro: its AI chose again from her ceiling wait
(`made ours mid-move`), and its state pulled B's copy back to that wait once B's event ended. She never turned or
attacked in either game, and a hit did nothing.

**Rule.** A boss whose owner's last sample plays an event's animation (`anim::IsEvent`: her `C01-...`, an `AS-C..`
cut) at a life above 0 stays with that owner: no near rule and no chase moves it (`Session::plays_event`, stat
`boss_kept_in_event`). The rules before it still apply: an owner that stands still, leaves, loads or has not begun the
fight gives it on. Her first fight move (`Walk_Start`) ends the hold (but see NEXT2-54 below).

**Tests.** `session_test` (issue 150: no chase hand-over during `C01`; the chase asks once `Walk_Start` comes).

**Then (lane-2 NEXT2-51): the chase went to a game that had not begun her fight.** With that rule in, B owned her and
played her intro; A's copy showed B's `C01` while A's own game had played no intro. `BossPreBattle` read `C01` as "out of
the pre-battle pose", so `Readiness` held A ready for good (`fought_`), and once B's event ended the chase rule gave her
to A. A's AI went on from her ceiling find: she walked off and stood, no turn, no attack, in both games. Now an event's
animation (`anim::IsEvent`) says nothing in `BossPreBattle` (unknown, as no animation read): a copy that only mirrors the
owner's intro stays unready, the server keeps her with the game whose intro began the fight, and a copy is ready once
it follows a fight move (`Walk_Start`, `Walk`, ...). Test: `objects_test` (BossPreBattle, issue 150 lines).

**Then (lane-2 NEXT2-54): the chase came right after the owner's event.** B owned her, and B's Link found her (her
find event, `InsideTheDekuTree_BossAppear`, about 23 s). Her first move after it (`Walk_Start`) ended the hold above, and
no hit had marked a fight yet, so the chase rule gave her to A at once. A's copy had run its own AI through B's event
(`the copy runs its own`) and was still in her ceiling wait: A's AI chose again from there (row 149), A's game played
her find event again, then B's copy did the same, and her first attack came after about 70 s, past the 40 s watch. Now
she stays with that owner for `boss_after_event_hold_us` (15 s) after its event too (stat `boss_kept_after_event`). Her
first attack's end then passes her on by a turn. Test: `session_test` (issue 150: no hand-over during `C01` or within
the hold after it; the chase asks once the hold has passed).

## Leftover boss keys: who writes them (boss-sync-complete phase 5, read only, 0.14.1)

Read gate for phase 6 (bsc-leftover-rows). Sources: the RomFS AI dumps in coord `reports/design-boss-sync-adult2-tools/out`
(Ganon, Ganondorf, Twinrova; the BB lists in its `scan-*.txt`), Phantom Ganon's in `design-boss-sync-adult1-tools/out`, his
painting dumped with the same `dump.py` into `reports/bsc-leftover-read-tools/out`; code at release-0140 5aa97e49a.
Rule: a key gets a row (`coop_brain_state.h` kKeys) only with a writer in the boss's own trees and a reader whose
effect differs on a copy; no writer = stays per game. **Result: no row is proven, so phase 6 has nothing to build.**

- **Ganon, `DungeonBossGanon_IsRequestedMiddleDemo`:** written by action.root [37] (command
  `ChargeAttack:DoubleAttack_Demo`, on the AS trigger `QueryASGetTriggerEventFadeStart` [35]) and brain.root [37] (Leave
  of the `BossCommon.StartEvent 'MiddleDemo'` state [38]). Read by nothing: it is in no Ganon .ainb's blackboard list
  and no condition names it. No row.
- **Ganon, `DungeonBossGanon_IsStartMiddleDemoStartAction`:** written by brain.root [107] (Enter) / [168] (Leave) of
  state [106], under the `CurrentSequenceType` selector (already carried, `coop_brain_state.h`:326), and action.root [40]
  (`ExecuteOnce=False`, inside the same demo attack). One reader: utility.root [78], and only while
  `QueryEventMemberIsEventMemver` [52] is true (an event plays): look-IK off + whole-body animation [25]. Cosmetic,
  inside an event, and it follows a carried key in each game. No row.
- **Ganon, `DungeonBossGanon_CurrentEffectType`:** no `ExecuteBlackboardSet*` names it in any Ganon tree. Only
  utility.root holds it, where the native node [58] `ExecuteDungeonBossGanonEffectTypeProc` (no parameters in the
  dump) is the only candidate. No writer in the trees: it stays per game (his effects). No row.
- **Ganon's middle scene:** the brain asks `'MiddleDemo'` [33], but his `DungeonBossCommonParam` names only `Die`
  (`InsideGanonCastle_Dungeon_Boss_GetMasterSword` at 1% life; `Default` names none). That event is already shared
  (`coop_boss_scenes.cpp`:41 "Ganon (the sword falls)"). The demo attack's body and animation come from the owner's samples.
- **Ganondorf's `Parry` on a copy:** action.root command `Parry` [0] (`action.parry.module`). Its rally state is
  module-local (`BlackboardType=0`: `ParrySuccessNum` [25], `CurrentRallyNum` [152], `NextParryType` [112]/[36],
  `IsReflectedOnce` [37]) or AS-side (type 3: `ParryASPlayRate` [49]/[57]). None of these is an actor key that kKeys
  can carry. design-boss-rally-0151 P-A: the ball is one shared ball, so only the owner's Ganondorf answers a return
  (its own `Parry*` / `LightBallDamage_*`) and every copy plays the owner's verbs; the copy's own answer
  (`NoteOwnRally`) is gone.
  Not seen in a game. No row.
- **Phantom Ganon's painting (P1):** `Obj_ForestTemple_PhantomGanonPainting_A_01.root`: its state is the native
  `SelectorPhantomGanonAppearPointActor` [12] (Appear / Disappear / BattleStartDisappear / Dummy), told by its own
  game's Phantom Ganon (`ExecutePhantomGanonRequestAppearPointShuffle`, LandBattle actionseq [7];
  `OneShotPhantomGanonRequestSendDisappearNotification` in his disappear, disappearbackwards and interruptsmalldamage
  modules). Its light and sound are its own nodes: `ExecuteModelRigLightIntensity` [43], `ExecutePhantomGanonPaintingProc`,
  XLink emit/fade, `ExecuteControlPhantomGanonRunSE` [67], AS `BrushStroke_Move`. Its keys
  (`PhantomGanonAppearPointActor_IsTrig*`) are written by its own tree every frame from [12]. So the lit state is its own AI
  and effects, not his AS slot 0. Nothing outside its own game writes it: per game, cosmetic (the riders are grouped,
  "His painting show follows him" above). No row (the same as adult1 r6).
- **Phantom Ganon made ours in his painting ride (`Run`, fix-phantom-ride-handover-0152, `coop_painting_ride.h`):** he
  stands in `Run` until his game picks the next painting (main+0x27831b0), and it picks only while no painting reports a
  running show. A painting asked to disappear waits for a trigger his own Disappear move sends, and a show ends only when its
  performer's `PhantomGanonPerformer_IsDuringPerformance` went on and off: after a hand-over either can be missing for good,
  and his AI choosing again changes neither. So the new owner sends the trigger after 10 s in `Run` (20 s in
  a ride not handed over: a good one took up to 16 s), ends the shows 10 s later, and gives the picked painting's notice
  after 20 s without one. Lines: `painting ride: ...`. The take-over watch judges `Run` only after 40 s.
- **Twinrova, `Twinrova_MoveDir` / `_CurrentTargetPosIndex` / `_PreTargetPosIndex`:** written (`ExecuteOnce=True`) from
  the native `QueryTwinrovaSelectMoveTargetPos` [114] (`OutputOnlyOnEnter`) in the LandBattle actionseq ([115]/[84]/[13],
  [131]/[130]/[129]), _Middle and _Climax (same nodes), and rushattack.module [102]/[17]. Read by run.module (MoveDir to the
  AS-side `FlyMoveDir` [6]) and rushattack.module (`FlyMoveDir` [103], the index to `TargetPos` [19]). On a copy her
  place is the owner's samples and a put-in names the owner's places (`coop_boss_native.h`:213-225). After a hand-over the
  new owner's actionseq picks again when it enters. A proven effect is at most the fly lean. No row. They stay watch keys
  (`coop_brain_state.h`:377-379), so the boss watch (phase 1) shows any drift.

## Bongo Bongo's messages: who sends, who takes (boss-part-targets phase 5, read only, 0.14.1)

Read gate for phases 6a/6b (issue 150; design `design-boss-part-targets` B2, N2). Sources: the RomFS AI dumps in coord
`reports/design-boss-sync-adult2-tools/out` (body, RightHand, LeftHand: the LeftHand actor runs the RightHand trees and
keys), node inputs decoded from the same packs and main (build e0f3ccfa, `dump/main.plain`, addresses main+X, read with
capstone); the scripts and their outputs are in coord `reports/read-bpt-5-bongo-tools/`. A message is the game's actor
message, as Twinrova's ("Battle manager orders" above): +0 the sender's actor id, +4 the type, the payload after it,
posted through main+0x28bbf60. Bongo's types are `0x3426000N` (the node input `MessageId`).

| message | sender | receiver | when | proven by (file/offset/name) |
|---|---|---|---|---|
| `0x34260000` order, payload {s32 `StateId`, the body's matrix} | body: `OneShotBongoBongoMessageSend` (vtable main+0x49f4be8, execute main+0x28bc3e0). Input `HandIndex`: 0 both, 1 RightHand, 2 LeftHand, each found by name in the body's ActorHolder (main+0x2db8070) | the hand: `ExecuteBongoBongoHnadUtility` (vtable main+0x4983c30, receivers made at main+0x264eb20), handler slot 39 main+0x264ecb0: hand key `..._RightHand_ActionState` (s32) = StateId, `..._RightHand_ParentMtx` = matrix | LandBattle actionseq: Attack [4] Right / [6] Left (StateId = selector [7] outputs `SendIdRight` / `SendIdLeft`), then [53]/[54] record it in `RightHandState` / `LeftHandState`; Counter [9]/[11] and PreCounter [32]/[34] (same outputs); Attack follow-ups [77]/[74] (2), [66]/[63] (11); AllHandDown [26]/[27] (6), [18] (both, 5); Frozen [45]/[47] (14); Wait [1] (both, 0), [36] (both, 11); Counter-false [84] (both, 11); ReturnInterrupt [93] (both, 0); action.frozen [24]/[25] (0); smallDamage [12] (both, 12); rushAttack [58] (both, 13) | node inputs `io-msg.txt`; `dis-hand-handler.txt`; main+0x28bc3e0 (HandIndex 0 falls through RightHand into LeftHand, 2 = `"LeftHand"`) |
| `0x34260001` action end | each hand: `OneShotBongoBongoHandMessageSend` (vtable main+0x49f4a48, execute main+0x28bbba0). No target input: the node walks its actor's links and takes the one named `Enemy_DungeonBoss_BongoBongo` | the body: `ExecuteBongoBongoUtility` (vtable main+0x4984048, receivers made at main+0x2650180), handler slot 39 main+0x2650550, receiver +0x40: body key `ActionEnd` = true (after a check against each living hand, main+0x2650628..0x2650974) | hand LandBattle: Leave of every attack state ([7] 1, [13] 8, [22] 4, [27] 9, [32] 3 Clap, [37] 14), the default state's [15]; interruptfrozen [26] | `dis-send-clapcheck.txt`; `dis-body-handler*.txt` |
| `0x34260002` ready | hand: `BodyAttackPre` module [14] | body handler, receiver +0xa8: `PreparationRight` / `PreparationLeft` = true, chosen by comparing the sender id with the ActorHolder's RightHand / LeftHand actor id (+0x3e8) | the hand's body-attack lead-in | main+0x2650678..0x2650798 |
| `0x34260005` clap ready | hand: clap module [136] | body handler, receiver +0x110: `PreparationClapRight` / `PreparationClapLeft` = true, by sender id as above | in `BasicAttack:Clap`, before the clap | main+0x26507a4..0x26508cc |
| (no message) clap go | — | each hand reads the BODY's blackboard: `QueryBongoBongoClapMessageCheck` [143] (execute main+0x29ca460) walks its links to the body and is true only when `PreparationClapRight` and `PreparationClapLeft` are both true | while both hands wait in the clap | main+0x29ca4e0..0x29ca548 |
| `0x34260003` counter interrupt | body `OneShotBongoBongoMessageSend` [42] Right / [43] Left | hand handler +0xa8: `IsInterruptAttack` = true | LandBattle Counter branch | `io-msg.txt`; main+0x264ed6c |
| `0x34260004` force interrupt end | body: `SelectorBongoBongoActionSeq` itself (vtable main+0x4afad18, update main+0x2b13d40 calls main+0x2b156f0 at +0x2b14178), to RightHand or LeftHand by its index +0xd0 (name table main+0x4afacf8) | hand handler +0x110: `IsForceInterruptEnd` = true | when both of the selector's interrupt flags (+0xe2, +0xe3) are set, before it goes to its interrupt child | main+0x2b14080..0x2b1417c |

Hand states (the hand's LandBattle selector [1], S32 cases, each attack's `ExecuteBSASetActionVerb` verb 112 + variation):
1 `BasicAttack` (punch), **3 `BasicAttack:Clap`**, 4 `:Swipe`, 8 `:Crush`, 9 `:NigiNigi`; 2 verb 12, 12 verb 132, 14 verb
131, 0/10/11 verb 40. Targets: the body's selector reads the body's own target (`TargetPos` <- [30]
`QueryTargetGetTargetInfoActor`); no message carries a target or a player; each hand runs its own target nodes
(`QueryTargetGetTargetInfoActor` x8, `QueryMathCalcDirAndDistToTarget` x46, `Common.MinimumPerceptionSetTarget`). In co-op both hands run in the body's owner's game and their slot 0 is set to
the body's pick, except in 3 and 9 (boss-multiplayer.md, "Bongo Bongo's hands").

**two-hand order = the order `0x34260000` with StateId 3 (`BasicAttack:Clap`) to both hands (Attack [4] and [6]),
out while the body's `RightHandState` and `LeftHandState` are both 3 and its `ActionEnd` is still false** (Attack's
Enter sets `ActionEnd`, `PreparationClapRight` and `PreparationClapLeft` to false, [23]/[90]/[91]; the hands'
`0x34260001` sets `ActionEnd` again). The only joined step is the clap go: both ready flags live in the body's game.

For 6b: the hand takes orders in one place (main+0x264ecb0, a wrap like 0036's) and the body takes answers in one place
(main+0x2650550), which matches the sender id against its own game's hand actors: a carried answer must be put with
that game's hand id as sender. A copy hand's own AI also posts 1/2/5 to its game's body.

**NOT proven:** the clap's aim (`QueryBongoBongoClapAtChoice`, main+0x29ca0a0: reads the body's
`IsInterruptLeftHand`/`IsInterruptRightHand`; its aim inputs are not decoded), so whether both hands aim at one
actor; that the selector [1]'s input key is the hand's `ActionState` (a blackboard input, read); the exact check before
`ActionEnd`; how the selector picks `SendIdRight`/`SendIdLeft` (native, attack list in `BongoBongoParam`, not dumped)
and whether it still picks the clap with one hand dead; HandIndex 1's branch (main+0x28bc5c0, read as RightHand); who writes
`IsInterruptLeftHand`/`IsInterruptRightHand` (native main+0x264c728, owner class not named). Not seen in a game.

### Bongo Bongo's on-stage check (bongo-poison-idle, read only)

Read from main (build e0f3ccfa) and `BongoBongoParam`; not seen in a game.
- `SelectorBongoBongoActionSeq`'s update (main+0x2b13d40) calls main+0x2b146f0 at +0x2b13f20 and +0x2b13fb8 and puts the
  answer in its output `IsOnStage` [node+0x198].
- True when all three hold: the distance on the floor plane from the stage's centre [node+0xd4..0xdc] to `TargetPos`
  [node+0x178] is at most a float of `BongoBongoParam` (taken to be `DamageStageRadius`, 12.0 m: the only stage radius in
  it); the target is not more than 1.0 m below the centre; slot 0's target is not in state 7 (main+0x3062550; what that
  state is, is not known).
- `TargetPos` is the place of slot 0's target. The owner's own Link is not asked for.
- The centre is the body's blackboard Vec3 `Enemy_DungeonBoss_BongoBongo_CenterPos`. Who writes it was not found; the
  drum's middle (-138.3, -11.5, 22.0) is used for it.
- While it is false in the Wait child, the wait counter [node+0x20] (300 frames, 5 s) is set back to full every frame.
  So he attacks only after 5 s in a row with a target on the drum. Solo: Link off the drum, no attacks.

## Gohma's intro skipped and her AI restarted on a second visit (fix-boss-gohma-intro-0151, 0.15.1)

**Seen.** Owner, rc-0151-2 boss tour (local co-op): "after the entering cutscene the Gohma introduction never plays";
she stayed on the ceiling, then walked into a wall for good. The host had fought her once before the tour's second
run; the run put her flags back and warped both games to the Deku Tree's entrance (the same scene).

**Why (root cause, co-op).** `CoopBoss::Readiness` kept "fought" (her body seen out of the pre-battle pose) until our
Link left the boss's *scene*. The host's first fight left it set; on the next visit, her intro not played, the host
read ready in her ceiling wait, the server gave her to it (the guest unready: `hand-over ... unready`), and the
take-over watch (`Table::StillWatch`) judged `Pre_Battle_Ceiling_Wait` stuck and restarted her AI from its root
twice (`take-over stuck: restarted ('Pre_Battle_Ceiling_Wait' ...)`): she left the wait with no intro.

**Why (tour).** Every boss preset set its quest to the fight's own step (Gohma `Get_StoneOfForest` DefeatBoss), the
step row 1949 found arms the game's NoEscape box outside the room: the host's game asked `OutOfNoEscapeArea` right
after the tour's place and was warped in.

**Now.**
- `Readiness::Visit(Sync::Visits())`: what one visit learnt starts over at each room change of our Link, also in the
  same scene (a warp to the entrance, a continue, a walk out and in).
- `StillWatch` never judges a pre-battle wait (`anim::IsPreBattle`): a wait her own AI chose; row 303's finder rule
  moves her to the Link who finds her.
- Presets put the step before the fight (`CoopQuests::OutOfFight`): Gohma MeetBoss, King Dodongo DungeonStart,
  Barinade Step13, Volvagia MeetBoss, Phantom Ganon Step06_2. Morpha, Bongo Bongo and Twinrova keep theirs (the
  steps before their fights are armed too: `CoopQuests::FightBoxes`); Ganondorf and Ganon's quest has no fight step.
- Solo: no session, no readiness, no take-over: nothing changes.

**Tests.** `boss_test` (readiness per visit), `boss_native_test` (no take-over restart in her three ceiling waits),
`test_kit_setup.py` (no preset sets a row-1949 fight step). **Not proven in game.**

## A boss stun works only for the fight's starter; Gohma hangs at the start (fix-boss-stun-0152, log only)

Reported 2026-12-21 by two players: King Dodongo stunned by the guest's bomb takes hits only from that guest;
Barinade can be stunned only by the fight's starter; Big Octo takes no stun from the guest's boomerang, and a host
stun lets the guest hit; Gohma hangs in the air at her fight's start until she climbs. The cause needs a game run,
so each cause guess is its own `coop: objects: share` log line (code in `coop_objects_sync.cpp`, test
"fix-boss-stun-0152" in `tests/lichii/objects_test.cpp`):

| Line | Where | What it means |
|---|---|---|
| `boss stun guess A` | owner | A guest's stun came with no hit record: nothing to replay, the owner's boss is not stunned. |
| `boss stun guess B` | owner | It had a record, but the owner's boss takes no hits or has no life read: not replayed. |
| `boss stun guess C` | owner | The replay was dropped 300 ms on (no life read, no hurt writer, takes no hits, dead). |
| `boss stun guess D` | owner | The replay was written, but the owner's game played no stun in 1.5 s: the replayed hit (a sword hit with the record's kinds) does not reach the boss's weak-point interrupt (KD's bomb in the mouth, Big Octo's boomerang, Barinade's stem). |
| `boss stun: ... stunned our ...` | owner | The replay did stun the owner's boss (for a part: its boss). Neither this nor D is said when the boss was in a stun already, was handed on or died. |
| `boss stun guess E` | guest | The guest's no-life hit on the boss copy is not read as the guest's own (no Link or shot of ours its attacker): no stun goes to the owner. Not said when another player's shot copy hit there. |
| `boss copy guess F` | guest | The boss copy is over 2 m off its owner's newest place, or plays another animation, for 1 s (said at most every 10 s). For Gohma at the start: compare the two heights. |

With guess D the fix is a weak-point hit of the right kind on the owner's side; with A, B or C the owner never gets
or keeps the stun; with E the guest's hit is not tied to its Link; with F Gohma's copy is not placed from her owner.

## Gohma's copy goes through the floor when she drops (gohma-drop-copy, issue 150)

Seen in one two-game run: the host looked up at Gohma, her event began, and on the guest's screen she went through the
floor for about a second (the guest's `boss copy guess F` line: 35.3 m off her owner's place, below the floor).

**Cause.** Her event puts her elsewhere in one step: 17.6 m between two walks of the owner's game. The owner's walk
works out a speed from the change of place, so the sample said several hundred m/s. The guest's copy runs on past the
newest sample for up to 150 ms and then rests 75 ms' worth of that speed further, here twice the jump: below the floor.
She then stood still at the place already sent, so nothing was worth a sample until the 1 s still sample came. The
height and the distance worked out this way match the guest's log line; the speed itself is not in the log.

**Change** (`coop_objects_sync.cpp`, the owner's side, no protocol change):

- A step faster than 100 m/s between two walks (`kPlacedSpeedSq`) is the game putting the actor elsewhere: it is sent
  with no speed, so a copy goes to the place and stays there. This holds for every shared enemy.
- An enemy that stops (its last sent speed over 0.2 m/s, now not) sends one sample at once, not before 50 ms after its
  last one. This also covers the same jump in a long frame, where the speed comes out under 100 m/s. This too holds for
  every shared enemy.

Test: "gohma-drop-copy" in `tests/lichii/objects_test.cpp`. **Not yet seen in a game.** The players' report that Gohma
"hangs in the air" at the start may be another fault: this one puts her too low.

## A copy "does not take verb 233": the far-distance move is each game's own (fix-enemy-verb233-cause-0153, 0.15.2)

Many reports said "the owner's move (verb 233) was asked again 3 times, not taken", for every kind of enemy, mostly
with the copy's slot in verb 40. The game names its 282 action verbs in one table (main+0x4b4abc8, a string pointer per
verb): 233 is `ModelOnlyLOD`, 40 is `Wait`, 93 is `Dive`. No enemy AI asks 233. Its one request is static
(main+0x4e29170, no asking node) and is asked in one place, the actor's own pre-calc (main+0x2c1bbb0, the call at
0x2c1cea8), once each time that game starts to show the actor as a far model for its own Link. So it says how far one
player is, not what the enemy does, and sending it to the others was the bug.

**The rule.** Each game runs its own 233 and nobody else's: an owner's is not recorded or sent, a copy's own reaches
the game, and one that an older version still sends is dropped (the owner's last real move stays the copy's move).
Nothing in the game ends 233 except the AI's next move, and a copy's AI is answered by us, so after a copy's slot ran
its own 233 the owner's move is asked again, once (`Table::LodRan`). With no owner's move of that slot to ask (its
owner's enemy has asked none yet), the copy's own AI's next ask runs instead, until the slot is past 233.

**Log.** Once per kind: `coop: bosses: <kind>: its far-distance move (ModelOnlyLOD, verb 233) is each game's own: not
synced`. The `ours sent` line ends with the counts: ours not sent, those of copies, an owner's not put in, and the
owner's moves asked again after one.

**A copy our game shows as a far model** is asked nothing (phase 2). Its actor is present (state 4), but its request
mask (actor +0x464) skips its calc (bits 0-1) or gates its BSA update (bits 0xC4), so its slots keep what they held and
answer every ask busy, whatever the verb. `CopyAwake` reads that mask beside the actor state; such a copy is treated as
one asleep, and gets the owner's state now once when our game runs it again. A boss or its part counts so only by the
calc skip: the gate alone may be a pause of a few frames, and a boss's changes are put in order, never dropped. The
`asleep in our game` line then says `state 4, requests 0x... (+0x464)`.

## Steps on the way to a boss that block saving (A256)

**Problem.** After some co-op sessions a player could not save any more: Save grey, every autosave refused, also with
the mod not loaded.

**Why.** At a step whose RSDB Challenge row is IsMiniGame the game's GameSafety manager refuses saves, unless the step's
safety setting allows them. Four such steps on the way to a boss or a song were shared. The game never saves at one
itself, but another player's step went into our GameData, a save kept it, and the next load gave our manager that step
with Link far from the room that ends it.

**Now.** `Get_StoneOfForest` GoToBossRoom, `SageOfForest` Step06_1_1 and Step07 and `SubEvent_GetStormSong` step04 are
each game's own (`CoopQuests::Quest::own`): others see the step below, and each game sets them itself. They are no fight
(`no_save`): a game that stands at one still takes a shared step past it.

- A save that holds one is put on the step below at our own load (`CoopBossBeaten::SavedFightStep`), in GameData and in
  the manager; if the boss's death was played in that save, on the step her death sets, so no beaten boss comes back.
- The same list (`CoopBossBeaten::SavedFights`) moves out a fight the manager kept over a load (Try Again at a boss, in a
  session). A step that blocks saving is put right after Try Again too; a fight step in the save is then left alone.
- Once the manager is seen out of the step its ask ends: some of the four are set by a room with no event, and a step our
  Link reaches seconds after the load is his own. A session that shares no flags is mended as with no session.
- `InsideTheDekuTree_BossArea_ShutIn` goes to 0 with Gohma's step (`TrapFlagsToClear`), at the load and when the host
  loads a save with her alive: her door trap, the only setter of GoToBossRoom, is asked only while it is 0. The room's
  logic does not read the event's played flag; it goes to 0 too, as in a save made before her room.
- The steps after a boss (GoToWarpPoint, EscapeDungeon, and the like) stay shared: their setting allows saving, and a
  beaten boss must never read as alive.
- With or without a session (`coop_saved_fights.h`): a load made alone is put right alone, so a later Host or Join never
  takes the step of a player who really stands in the room for the save's.

**Tests.** `quests_test`, `boss_beaten_test` (A256), `test_kit_setup.py` (the presets). The cause was shown in the game;
**the fix is not yet proven in the game.**
