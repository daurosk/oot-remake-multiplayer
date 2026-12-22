# Sync coverage: what is shared between games, and what is not

The goal (Alex, 2026-11-11): everything one player does to the world is the same in every game, **live** (not only after a room reload), and nothing one player does can leave another unable to continue. This page is the map for that work. The fix branches (`dungeon-live`, `breakables`, `softlock-audit`) update their own rows when they change something.

State on `dev` at d6aba6a45 (protocol 29, `kProtocolVersion` in `coop/protocol/messages/session.hpp`); the rows were read from the code on 2026-12-13 and the protocol number checked on 2026-12-21; nothing was run for this update. [Added for protocol 10](#added-for-protocol-10) is history. Sources are the docs named in each row and the reports of the chunk 3 and 4 test turns (integrate-p6, integrate-p7). The actor classes are read from the romfs (`Pack/Actor`, 8,373 packs, grouped by name).

Code paths are under `lichii/hook/` unless they say otherwise.

**P1 marks**
- **COVERED**: code on `dev` shares it. "Not seen in a game" means no game run or player log has shown it working.
- **UNKNOWN**: the code does not settle what the other game shows; the text after it is the one hand check that would.
- **TRUE GAP**: nothing shares it and it can block or split players. None was found without a tracker row on 2026-12-13.

**Columns**
- **Path** is the code that shares it:
  - *flags*: named Bool/Int flags, by the flag watcher ([flags.md](flags.md)).
  - *keys*: 64-bit placement keys ([dungeon.md](dungeon.md), "The placement keys").
  - *take*: chest-sync's remove step for a taken key, `CoopObjects::RemovedWhenTaken`.
  - *objects*: the enemy sharing: owner, life samples, `DAMAGE` ([objects.md](objects.md)).
  - *world*: `WorldSync` with `WORLD_BREAK`, `WORLD_MOVE`, `WORLD_PLACE`, `WORLD_HIT` and `SIGN_CUT` ([world.md](world.md)).
  - *grass*: `GRASS_CUT`.
  - *drops*: `CoopDrops`, one roll per drop and `DROP_TAKE`.
  - *items*: the item rules in [items.md](items.md).
  - *spawns*: things a player makes ([spawns.md](spawns.md)).
  - *boss*: `BOSS_ROOM` ([dungeons-boss.md](dungeons-boss.md)).
  - *none*: not shared.
- **Live** says when the other game shows it:
  - *live*: the loaded copy changes at once.
  - *reload*: the value is shared, but the other game shows it only when the room loads again.
  - *?*: the value is shared, but whether a loaded copy reacts was never seen.
  - *-*: not shared.
- **Proven**:
  - *game*: seen in an autotest run, with the run named.
  - *logs*: the right log lines, but nothing seen on screen.
  - *unit*: unit tests only.
  - *-*: none.
- **P** (priority): P1 can softlock or block progress; P2 is a visible desync; P3 is cosmetic.

## Breakables

| Object | Actors (romfs) | Path | Live | Proven | Risk if not shared live | P |
|---|---|---|---|---|---|---|
| Pots | `Obj_Pot_*` (15), `Obj_ShadowTemple_SkullPot_*`, `Obj_Gerudo_HorsebackArcheryPot_*` | objects (life) + world `WORLD_BREAK`; code `coop_world.cpp:84` | ? | unit | Two drops, or a pot whole on one screen. A Shadow Temple skull pot holding a key is a *keys* row, kept, not removed | P2 |
| Crates | `Obj_BrokenBox_*` (5) | objects + world; code `coop_world.cpp:84` | live (4.6 s late) | game (`pots`, 2026-11-09, 3 runs) | - | P3 |
| Liftable rocks | `Obj_LiftRock_*` (7) | objects (gone near Link) + world; code `coop_world.cpp:84` | live | game (`rock`, thrown; chunk 3 lift) | Carried rock not seen moving | P2 |
| Bomb and hammer rocks | `Obj_BrokenRock_*`, `Obj_*_BrokenRock_*`, `Obj_Common_Fragment_Broken*Rock` | objects + world; dungeon ones also *keys* + *take*; code `coop_world.cpp:84`; overworld ones that stay done `coop_dungeon.cpp:1616` | ? | unit | A rock that blocks a path (Dodongo, Death Mountain): open in A, closed in B. B can bomb its own | **P1** COVERED (not seen in a game) |
| Cracked walls and floors | `Obj_*_CrackWall_*` (Dodongo, Shadow, Spirit, Water), `Obj_*_CrackFloor_*`, `WallCrack` | dungeon *keys* + *take* (removed); overworld: world; code `coop_world.cpp:84`, `coop_objects_sync.cpp:102`, `coop_dungeon.cpp:1102` | live via *take* | logs (chest take path, 2026-11-10) | B cannot pass a wall A opened if B has no bombs | **P1** COVERED (no wall seen on screen) |
| Spider webs | `Obj_InsideTheDekuTree_SpiderWeb_*`, `*InteractiveSpiderWebParts*`, `Obj_InsideGanonCastle_SpiderWeb` | *keys* + *take*; code `coop_objects_sync.cpp:6000` (burn), `:102` (take) | live via *take* | game for the Deku Tree torch web ([known-issues.md](known-issues.md), "Works"); else unit | Deku Tree floor web: B cannot drop down | **P1** COVERED |
| Red ice, ice over switches | `Obj_RedIce_*` (8), `Obj_Ice_A_01` | *keys* + *take* (all dungeon placements keyed); world gone-near-Link overworld; code `coop_objects_sync.cpp:102`, `coop_world.cpp:84` | live via *take* / world | unit | Zora's Domain / Ice Cavern path blocked for B without blue fire. `Obj_LakeHrl_Ice_*` is scenery (model and physics only, no life or destruction; breakables audit) | **P1** COVERED (not seen in a game) |
| Ice pillars | `Obj_BrokenIcePillar_*` (4) | objects + world | ? | unit | - | P2 |
| Grass tufts and bushes | `Obj_Plant_Grass_*`, `Land_kokiri_Plant_*`, `Obj_Plant_DestructibleGrass_Base` | objects + world (deleted 0.4 s after) | ? | unit (life 0 alone failed in a game) | - | P3 |
| Field grass | foliage, no actor | grass `GRASS_CUT` | ? | unit | - | P3 |
| Signs and signposts | `Obj_SignBoard_*`, `Obj_*_Signboard_*`, `Obj_GuidePost_*`, `Obj_*_GuidePost_*` | world `WORLD_HIT` + `SIGN_CUT` | ? | logs (sign 20261110-122750: 11 of 11 words written in B; pieces not in view) | - | P3 |
| Beehives | `Obj_Kokiri_Beehive_*` | objects + world | ? | unit | - | P3 |
| Bomb flowers | `Obj_BombFlower_*` (4), its fruit | spawns (row 332): our lifted fruit goes out as an `Item_Bomb` (held stand-in, flight, explosion) | live | - | The plant is each game's own (it regrows); the rock it breaks is a *Bomb rock* row | P2 |
| Falling floors (Deku Tree) | `Obj_InsideTheDekuTree_FallingFloor_*` (`FallingFloor_A_03` has no saved key in the game, so it cannot be keyed) | *keys* + *take*; code `coop_world.cpp:225`, `coop_objects_sync.cpp:102` | live via *take* | unit | B cannot fall to the next floor | **P1** COVERED (not seen in a game) |
| Falling floor (Shadow Temple) | `Obj_ShadowTemple_FallingFloor_*` (`FallingFloor_A_03` has no saved key in the game, so it cannot be keyed) | *keys*, kept (stays as ground); the unkeyed `_A_03` a world *shifter* (breakables-2) | reload; `_A_03` live | unit | Shown fallen only after a reload | P2 |
| Path pieces that move when hit | Fire Temple `HammerDropFloor`, `HammerDropPillar`, `HammerStair` (7, no key), Deku Tree `FallingLadder_A_01`, `FallingFloor_A_03` (no key) | world *shifter*: `WORLD_MOVE`/`WORLD_PLACE`, held in B (breakables-2); code `coop_world.cpp:225`, `:1413` | live; late joiner by the server's place | unit | Before: not shared at all | **P1** COVERED (not seen in a game) |

## Pickups

| Pickup | Actors | Path | Live | Proven | Risk | P |
|---|---|---|---|---|---|---|
| Drops (rupees, hearts, ammo, magic from enemies, pots, grass, rocks) | `Obj_Rupee_*`, `Obj_Heart`, `Obj_DekuSeed`, `Obj_DekuNut`, `Obj_DekuStick`, `Obj_ArrowBundle_*`, `Obj_Bomb`, `Obj_MagicJar_*`, `Obj_Fairy` (breakables) | drops `DROP_SPAWN`/`DROP_TAKE` | ? | unit; issue 102 open (a bush drop taken twice in a player test) | Taken twice, or different drops | P2 |
| Placed rupees and recovery hearts | `Obj_Rupee_*`, `Obj_Heart`, `Obj_Heart_InWater` placed (170 keys, reset type 88) | key64 shared (breakables: IsPickup) + *take*; code `coop_objects_sync.cpp:2646` | live via *take*; back on a load as in one-player | unit | - | P3 |
| Gold Skulltulas and tokens | `Obj_RupeeToken` (85), `Item_Token_Gold` | *keys* (dungeons; overworld through the flags file) + *take*; count delta; code `coop_dungeon.cpp:1102`, `coop_objects_sync.cpp:2646` | live via *take* | logs (chunk 2); issue 89 open | Counted twice, or left in B | P2 |
| Heart pieces | `Obj_Heart_Piece*` | key + count delta | ? | unit | Taken twice | P2 |
| Heart containers | `Obj_Heart_Container` | key + `MaxLife` max | live | game (hearts 094002: B 16 -> 20) | - | P3 |
| Small keys | `Obj_Dungeon_SmallKey*`, chest contents | `DungeonInfo.<d>.SmallKeyNum`, one shared count (delta); code `coop/host/src/flag_watcher.cpp:1871` (count change) | live | unit; double key with the near rule (deku-softlock check 5) | A spends the last key: the count drops in B too, and B's door must open (*Locked doors* row), or B is stuck at a locked door with 0 keys | **P1** COVERED (open: BACKLOG fix-small-key-edges) |
| Gold Skulltula token | `Obj_Token_Gold` (no placement; made at the Skulltula's death) | world `WORLD_BREAK` under its Skulltula's id + the Skulltula's key64 set in B (breakables-2); both at once: one token back ; a host setting (`coop_gold_mode.h`, branch `token-share`): **Shared** (default) also makes the token in B when B's copy went with no death (`WorldSync::OweToken`, made by the director after 4 s, a second one deleted, its keys written at our pickup); **Not shared** (race): no objects sync, no `WORLD_BREAK`, keys, count and IsGet kept in each game (`FlagWatcher::keep_local`); a guest's race is kept per player and per host playthrough beside coop.ini (`gold-race/<race id>.txt`, the id in the host's `MOD_SETTINGS` `gold_race`), put into the host's save at join and Resync and back into the game after each load; [world.md](world.md), "Gold Skulltulas: shared or not"; code `coop_world.cpp:1032` | live; reload: the server's break and the key | unit (gold mode, race kept per host, world owed token, keep local) | Before (#89): taken in A, still in B, also after B reloaded the room: a second token for the group. Before token-share: no token in B when B's copy was deleted with no death | **P1** COVERED |
| Small keys lying | `Obj_Dungeon_SmallKey*` (10 placements: Well, Shadow, Gerudo Fortress; not `Obj_MiniGame_SmallKey`) | world `WORLD_BREAK` (breakables-2; they have no 64-bit key, so the key path never worked for them); both at once: the second taker gives one back | live, no 3 m rule; late joiner by the server's break | unit | Before: taken in A, still lying in B: a second +1 in the shared count | P2 |
| Map, compass, boss key | `Item_Dungeon_*` | items OR | live | unit | - | P3 |
| Items from chests and events (Slingshot, Bow, bags...) | `Item_*` | items (any/max, capacity and ammo grants, load mend) | live | game (sling-give, sling-stick, 2026-11-10) | Fixed (issue 138) | P3 |
| Silver rupees | `Obj_Rupee_Silver`, `Obj_RupeeToken_Silver`, `Obj_silverRupeeCounter_*` (6 names, 17 placements) | rupee: *keys* + *take* + drops; counter: key, kept; `…_SilverToken_Appear/_Unlock`, `…_SilverRupee*` flags; code `coop_dungeon.cpp:1102`, `coop_event_result.cpp:967` (trigger guards, [dungeon.md](dungeon.md) "Trigger guards") | ? | unit | A split collection is meant to count in both games: the other player's rupees land as keys, and the largest one still missing waits so their rupees alone never complete our counter. Whether the counter really counts a rupee taken elsewhere was never seen | **P1** UNKNOWN: two players split one room's silver rupees; does the door open in both games |
| Magic beans, bean spots | `Obj_SmallFarm_A_01/_02` soils, `Obj_SmallFarm_A_03` lifts | flags: the 11 `IsPlantedMagicBean_SmallFarm.<soil>` Bools by the pickup rule for a named Bool (`share_pickup_named`: `FLAG_SET`, join snapshot, `FLAG_RESET`); each game's own soil and lift read the Bool; code `lichii/hook/coop_bean_spots.h` | ? | unit (`bean_spots_test.cpp`, `test_bean_spots.py`) | A soil or lift already loaded in B may show the sprout only at B's next load of the area (design-bean-plants-shared-0143, Not proven 1-2); bean count per player | P3 |
| Fairies | `Obj_Fairy*`, `Npc_Fairy` | none | - | - | - | P3 |

## Dungeon mechanics

Dungeon state is in named flags that the room logic reads ([dungeon.md](dungeon.md)); the flag sync writes them into every game (`coop_dungeon.cpp:90` named flags, `:1102` keys, `:1800` live-only flags, `:1840` unnamed saved Bools). A gimmick event whose result hangs on the room's own event asker has its outputs set or its event started in the other games (`coop_event_result.cpp`, `coop_live_events.cpp`); until then its played flag is held (`coop_dungeon.cpp:2166`).

| Mechanic | Actors | Path | Live | Proven | Risk if not live | P |
|---|---|---|---|---|---|---|
| Floor switches that stay down | `Obj_StepSwitch`, `Obj_Stepswitch`, `Obj_*_StepSwitch`, `Obj_InsideJabu_Jabu_Stepswitch` | flags (the room's `…_Switch_…`, `…_StepSwitch`); code `coop_dungeon.cpp:90` | live | game (Deku Tree compass plate and water switch, [known-issues.md](known-issues.md) "Works") | Door open in A, shut in B | **P1** COVERED |
| Floor switches held down (a player or block on them) | same actors; the held state is in the actor | no flag: another player's Link standing on our switch sets its `OnState` (host setting "floor switches", on by default); blocks press by their own physics; code `coop_lift_ride.cpp:185`, `coop_objects.cpp:3989`, `coop_switch_stand_mode.h` | ? | unit (`lift_ride_test.cpp`, `switch_stand_mode_test.cpp`) | Alex's case: "stands on a button that opens something". A holds, B's door stays shut. B cannot hold its own while A stands on A's | **P1** UNKNOWN: A stands on a hold switch; does B's door open and stay open |
| Timed torches | `Obj_CandleStick_TimeExtinguish`, reset type 280 | none (room-local) | - | - | Torches that burn out: each player lights their own | P2 |
| Timed switches (16 switch outputs with a timer, delay or gate) | the switches of the rows below | `SWITCH_STATE`: the presser's state is held on the other games' switch; code `coop_switch_share.cpp:163`, `coop_room_objects.cpp:215` | live | unit (`switch_share_test.cpp`) | A shutter or floor runs only for the presser | P2 |
| Eye switches | `Obj_EyeSwitch_*` (5) | flags; code `coop_dungeon.cpp:90`, `coop_eye_switch.cpp:19` | live | game (Deku Tree slingshot room, [known-issues.md](known-issues.md) "Works") | B's door or ladder stays: the Deku Tree ladder softlock (#129) | **P1** COVERED |
| Crystal switches (hit) | `Obj_SwitchHit_*`, `Obj_InsideJabu_Jabu_SwitchHit_*`, `Obj_LakeHrl_SwitchHit_*`, `Obj_LightSwitchHitBase` | flags; code `coop_dungeon.cpp:90`, `coop_eye_switch.cpp:19`, `coop_room_objects.cpp:215` | ? | unit | As above | **P1** COVERED (open: BACKLOG design-switch-hit-native) |
| Rusted and hammer switches | `Obj_FireTemple_HammerSlipPillar_*` (*keys*, kept), hammer floor switches `Obj_HammerSwitch_*` (no key; a faller too since breakables-2) | world `WORLD_BREAK` as a *faller* (breakables: life 0 written in B, again each second while it stands, at most 10 times; never moved, never deleted; the same pillars in the Gerudo Training Ground are covered) + *keys* for a reload; flags; code `coop_world.cpp:176` | live (breakables) | unit | B's pillar stands: a missing bridge in the Fire Temple | **P1** COVERED (not seen in a game) |
| Sun switches | `Obj_SolarSwitch_*` | outcome flags; the room event through the switch's `isLightMax`; code `coop_eye_switch.cpp:19`, `coop_room_objects.cpp:215` | ? | unit | The door's flag is shared; whether a loaded switch reacts live was never seen | P2 |
| Mirrors and light beams | `Obj_SpiritTemple_Mirror`, `Obj_SpiritTemple_RayShaft_*` | none (the mirror angle is not shared) | - | - | The light from a player's own Mirror Shield is their own; a door's flag is shared | P2 |
| Turned light mirrors (and the Shadow Temple statue) | `Obj_SpiritTemple_CapstanMirror` | world shifter: each turn is sent with its rotation; code `coop_world.cpp:216` | ? | unit | A mirror turned in A points elsewhere in B | P2 |
| Torches lit for good | `Obj_CandleStick_*`, `Obj_*_CandleStick_*`, `Obj_ForestTemple_SwitchCandleStick_*`, `Obj_Well_CandleStick_*` (key) | flags; Well torch key, kept; code `coop_dungeon.cpp:90` | live | game (Deku Tree torch only) | The door the torches open | **P1** COVERED |
| Shutters and barred doors | `Obj_*_SwitchShutter_*` (574 placements), `Obj_DoorChainLock*`, `Obj_Base_RestrictedDoor` | flags (`…_ShutterOpen`, `…_OpenDoor…`) + played events; code `coop_dungeon.cpp:90`, `coop_event_result.cpp:786` (asker results) | ? | unit (player reports of shut shutters, fixed since; the fix not seen in a game) | A walks through, B's stays shut | **P1** COVERED |
| Locked doors (small key) | `Obj_DoorChainLock*`, `Obj_*_DoorChainLock_*` | the door's open Bool (56 doors) + the shared key count; the lock stays and a key is lent at it ([dungeon.md](dungeon.md) "Locked doors"); code `coop_dungeon.cpp:1907`, `:1965`, `coop_world.cpp:1012` | ? | unit; no run has seen the second player walk through | The key is spent for everyone; if B's door does not open live, B is stuck (see Small keys) | **P1** UNKNOWN: A opens a locked door with B far away; does B get through it |
| Boss doors | boss key doors | items OR + flags; code `coop_dungeon.cpp:1965` | ? | unit | B needs the boss key: shared, so OK if the flag is live | P2 |
| Enemy-clear rooms | `Obj_EnemyCounter_*` (5 names, 51 keys, kept), `…_Clear`/`_Cleared` flags | flags + keys; enemies by objects (kills: issue 133 open); code `coop_dungeon.cpp:90`, `coop_event_result.cpp:822` (the last kill is kept until our event played) | ? | logs (Deku Babas placed in B, chunk 3) | B enters, the shutters close and B's own copies still live. Kills not shared means B must kill them again. A's `_Cleared` flag may open B's shutters while B's enemies are alive, or not at all. Either way B can be locked in | **P1** COVERED (open: BACKLOG fix-lost-kill-split; fix-enemy-no-owner merged after 026cc4061) |
| Water level (Water Temple) | `Obj_WaterTemple_WaterPlane*` (8+2), `WaterTemple_Room00_WaterLevel` (Int), `HavePlayedEvent.WaterTemple_WaterLevelChange01` | the Int `WaterTemple_Room00_WaterLevel` by the flag sync, live both ways; the game's own group mover (`GroundControlActor_ResidentMoveTo`) moves the planes of rooms 0, 6 and 14 ([dungeon.md](dungeon.md) "Movers with a group flag"); the `WaterTemple_WaterLevelChange…` Bools too; the played event is held until we leave; code `coop_dungeon.cpp:942`, `:552`, `:2166` | ? | unit; the Deku Tree's water moved live in B ([known-issues.md](known-issues.md) "Works"), the Water Temple never | Reload: the saved Int sets the level. Two players at two marks: the host applies them in order and every game takes the host's value, so the Int ends equal. Not known: whether the planes follow live, and the pieces that exist only by a flag (next row) | **P1** UNKNOWN: B stands in the main hall while A changes the level: does B's water move |
| Pieces that exist only while a flag holds (Water Temple planes, a waterfall, an air wall and the room 22 shutter, Forest room 7 water and elevator, Shadow tower steps, pillars and rubble, a Well water plane, Ice Cavern pots and red ice, a Jabu air wall; the list: `coop_presence_gates.inc`) | - | flags shared; no code adds or removes the piece, a probe only logs it: code `coop_presence_gates.h:45`, `coop_objects.cpp:3359` | ? | - | A may see the piece gone or there and B the opposite until B leaves and comes back | **P1** UNKNOWN: change the flag with B in the room; do the pieces change for B |
| Other water planes (Deku Tree, Jabu, Forest, Well, Lake Hylia, Zora) | `Obj_*_WaterPlane*`, `Obj_InsideTheDekuTree_WaterGate` | group flags (Deku Tree room G, Jabu room 14, Well, Forest room 7); Lake Hylia's refill and Kakariko's well are story flags; code `coop_dungeon.cpp:90`, `coop_story.cpp:439`, `coop_story_effects.inc:19` | ? | game for the Deku Tree (B's Link sank with the water); else unit | Lake Hylia's refill after the Water Temple is story state | **P1** COVERED |
| Push and pull blocks | `Obj_MovableBox_*`, `Obj_ForestTemple_MovableBox_*` (5), `Obj_FireTemple_MovableBox_*`, `Obj_SpiritTemple_MovableBox_*`, `Obj_LonLonRanch_MovableBox`, `Obj_SliderBox_*`, `Obj_AmosStatue_*` | world `WORLD_MOVE`/`WORLD_PLACE`; code `coop_world.cpp:164`, `:1413` | live | game (player test, issue 147: moved in both games; the later snap-back fix not run) | Blocks out of place: a block pushed into a hole or onto a switch in A sits elsewhere in B, and B cannot push it back | **P1** COVERED |
| Elevators and lifts | `Obj_InsideTheDekuTree_ElevatorLift*`, `Obj_InsideJabu_Jabu_ElevatorLift_*`, `*ElevatorLift*` | none for most (each game's own; start events left out on purpose). Lifts that start on a rider (Jabu-Jabu, Forest) move for a friend on them too: code `coop_lift_ride.cpp:14` | - | - | Each rides their own; OK as long as each lift works alone | P2 |
| Moving and rising floors | `Obj_*_MoveFloor_*`, `Obj_FireTemple_RiseFloor_*`, `Obj_FireTemple_SinkFloor_*`, `Obj_ShadowTemple_GimmickFloor`, `Obj_WaterTemple_FloatFloor*` | flags where switch-driven; looping ones put in phase by their pause counters, every counter class (the Fire Temple floors' by-plug waits too, design-looping-movers-phase-0143 phase 1); code `coop_counters.cpp` AlignPause. A free-running mover's clock is shared when it is a known word (a `GroundControlActor_WaveLoop` / `_Rotate` node's phase, #196). Spikes `Obj_MoveSpike_*` (design-looping-movers-phase-0143 phase 3; floor-place, PR #404, whose Fire Temple floors left it for their waits in phase 3): no wait at their ends and no rail node found (P0), so their place is put where the owner's spike is, by the game's setter, once in step, a reflect mid-track is no end of the rail (switch `LICHII_COOP_SPIKES=0`: per game); code `coop_platforms.cpp` `PlatformSync::FloorTick`. The Water Temple hookshot float floor's waits are lined up the same way (its placement in CoopRoomObjects, phase 2) | ? | game for Dodongo's looping lifts ([known-issues.md](known-issues.md) "Works"); Fire Temple floors, hookshot float floor: unit only (place: floor-place; counters: `counters_test.cpp`); spikes: unit only (`platforms_test.cpp`); Death Mountain Trail's rolling rocks: one maker, the lowest player number on the trail, its rocks shown everywhere and the others' spawners held (#84, 0.15.0; `coop_enemy_shots.h` IsTrailRock): unit only | Fire Temple `MoveFloor_A_01` was 3 to 10 m out on the same track (lane 2026-12-10); hookshot float floor about 2.5 m out | P2 |
| Spinning rooms, Forest Temple corridor | `Obj_ForestTemple_TwistedCorridor_*`, `Obj_ShadowTemple_RotateFloor` | the start events are left out (one-way, review of 41d5b76; row 173: `Dm_ForestTemple_0005`/`_0007` were still in the shared story list, so a friend in the corridor's room joined the turn, which toggled their corridor again and turned it round their Link; now in `kRoomStory`, neither sent nor joined, found from the game's flows by `story_requests.py` `room_turn`), BUT the corridor's own state flags **are shared** (in the scan list): `ForestTemple_TwistCorridor_IsReverse`, `ForestTemple_TwistCorridor01_IsConstraint`, `…02_IsConstraint`, and `ForestTemple_SageOfForest_TwistedCorridor_A_01` to `_04` | ? | - | If B's loaded corridor follows `IsReverse` live, it turns under B while B is in it or on the far side. If it follows only on a reload, B's corridor is in the other state from what B's room logic expects. Decided (dungeon-live): shared, but held while the player is in the Forest Temple and written on their next load or scene entry (docs/dungeon.md, "Held until the room loads"), so the corridor never turns under anyone | done (unit tests) |
| Shadow Temple boat | `Obj_ShadowTemple_PaddleShip_*` | event left out | - | - | Each player rides their own boat | P2 |
| Chests | `Obj_TBox_*` | *keys* + opened flags + *take*: shown open in B (`OpenWait` played), removed only if that never takes (issue 195); code `coop_objects_sync.cpp:2646`, `coop_chests.cpp` | live | unit (chest-sync-2); game: chest-other to run | B may still open a shown-open chest (double small key) | P2 |
| Chests that appear (switch, enemies) | `Obj_TBox_*` with `…_TBoxAppear`, `…TreasureBoxAppear` events | flags + played events | ? | unit | Chest missing in B: if it holds a needed item, the item is shared anyway | P2 |
| Song of Time blocks | `Obj_SongOfTimeBlock_A_01`, driven by `Obj_SongOfTimeSign_A_01` | flags: each sign's saved Bool `IsSongOfTimeSymbolChangeState.<sign Hash>`, 12 of the game's 13 (`CoopDungeon::SongOfTimeFlags`, both ways), plus the named room flags they set (`Firetemple_`/`Foresttemple_SongOfTimeBlock_A_01_Disappearance`, `SpiritTemple_Room16_TimeBoxRight_Appeared`, `SpiritTemple_Room22_MarkBlock_Appear`, already in the dungeon list); code `coop_dungeon.cpp:2074` | ? | unit (sot-blocks) | A plays, B's block stays. Blocks are in the Fire, Forest, Spirit and Ice dungeons, the Gerudo Training Ground, inside Ganon's Castle and the Sacred Forest Meadow; none in the Temple of Time. The 8 signs without isOnceOnly toggle and are shared both ways: two games playing at the same moment, the last writer wins, and a block a player stands on can go when another plays. Spirit Temple room 22's sign keeps no saved state (no isSaveGameData): its block comes back by `SpiritTemple_Room22_MarkBlock_Appear`. Not known: whether B's block moves live or only when B loads the room (the sign may read its Bool only at spawn) | **P1** UNKNOWN: A plays at a sign with B in the room: does B's block move |
| Hookshot targets, crumbling platforms, blades, guillotines, fire walls (spikes: moving floors row) | `Obj_*HookShotTarget*`, `Obj_CrumblingGanonCastle_*`, `Obj_ShadowTemple_*Blade*`, `Obj_FireWall*` | none (each game runs its own) | - | - | - | P3 |
| Falling ceilings, sliding climb walls | `Obj_ForestTemple_FallingCeiling_A_01`, `Obj_ShadowTemple_FallingCeiling_A_01`, `Obj_SpiritTemple_MoveClimbWall_B_*` | ceilings: both halves of the loop end with the leader's (pause counters, `coop_counters.cpp` AlignPause); the Forest one's start is its room's event. Walls: the frame of their looping animation (platform clock, `coop_platforms.cpp`), never written while our Link is on the wall (`IsClimbed`) | ? | unit only (`counters_test.cpp`, `platforms_test.cpp`) | - | P3 |
| Lens of Truth objects | `Obj_*_GlassTruth_*` | none (per player: each player's own lens) | - | - | - | P3 |
| Mini-boss and boss rooms | boss actors | boss `BOSS_ROOM` (all in, intro together) + named `…_Boss_Defeat`; code `coop_boss.cpp:234` | live | game (boss 20261110-124007: B moved in, intro) | Walk-out after the fight (boss-walkout, chunk 5); the blue warp and medal per player. A hand-over makes every move the new owner made, and a copy keeps its own move nodes per brain verb, its own start of another move than the owner's waits up to 60 frames, and a copy made ours with its own AI in another move goes on, and a copy counts the owner's Twinrova shots against its own AI's (component 29; nothing is woken by them) (Twinrova, 0.12.0; unit, game check pending). Per fight (0.15.0): the host's `boss end:` line and each guest's `boss watch: ... end` line say who got the intro, death and fight end and how far each copy drifted; what is the same for all and what is per player: [boss-multiplayer.md](boss-multiplayer.md#the-same-for-all-and-per-player-boss-sync-complete-closed-in-0150) | **P1** COVERED |
| Boss life and damage with more players | - | the server's `BOSS_DIFFICULTY`: counted for the players in the boss room (not those paused, dead or downed) at the boss's first hit; code `server/session.cpp:883` | live | unit tests | Not checked in a game. A boss whose damage skips the Life step keeps the session's values | P2 |
| Enemies | `Enemy_*` | objects (owner, life samples, `DAMAGE`; [objects.md](objects.md)); code `coop_objects_sync.cpp`, `server/session.cpp` | ? | - | An enemy alive in one game and dead in the other, or with another owner or life. Each game stands at its own frame, so a moving enemy's place is not compared. A copy whose damage step never takes our replayed hit (a Deku Baba's kept its hit id at 0xffffffff) now gets the owner's fall through its Life step 400 ms later, tied to the replay, and dies by its own death; before, it waited to the `kDeadGraceUs` delete (enemy-late-kill). A sleeping copy (its Link far away: no damage or Life step) keeps that fall until its Life step runs again, then dies by its own death or follows the hit (lane NEXT5b found it lost before; unit tests, not yet seen in game). Owner turns (ai-turns): Moblin, Lizalfos, Dinolfos, Stalfos, Like Like and Iron Knuckle go to the next near player at the end of an attack, once per 15 s at most, only with 2 fit players within 12 m and to one who owns fewer fighting enemies (docs/boss-multiplayer.md; unit tests, not yet seen in game). A stun with no life lost (nut, boomerang, hookshot) on a copy hands the enemy to the stunner, whose game has it stunned (ai-stuns; lane NEXT33: each stun shown in both games and handed over); a copy stunned by another player's shot copy asks nothing (unit tests, not yet seen in game) | P2 |
| Rolled spawns (the night Stalchild) | `Enemy_Stalchild*` | decider roll + `OBJECT_SPAWN` near; own roll apart (`Sync::RollerFor`, [objects.md](objects.md), "Rolled spawns") | ? | - | Shared while the players are within 40 m of where it rose; apart, each game rolls its own, so compare only in the same area | P2 |

## World and story

| State | Path | Live | Proven | Risk | P |
|---|---|---|---|---|---|
| Overworld doors, gates (Kakariko, Lon Lon, Gerudo, castle gate) | the story gates' flags and one-way list, the overworld obstacles that stay done; code `coop_story.cpp:439`, `coop_dungeon.cpp:1616` | ? | unit | A gate opened by story in A, shut in B | **P1** COVERED (not seen in a game) |
| Story events, cutscenes, medals and stones | items (medals and stones are items) + the overworld's story scenes and story gates (`CoopStory::Flags()`, [flags.md](flags.md#story-and-cutscenes-issue-173)); dungeon scenes, time travel and bosses not shared; code `coop_story.cpp:329` | live; late joiner by the host's table | unit | Before (issue 173): each player watched Saria and the owl; a guest behind the host kept the forest-exit wall | **P1** COVERED (not seen in a game) |
| Threads of Time (pause menu quest log) | the unlock flag `UI_IsFinishChallengeMenuOpenEvent` in `CoopStory::Flags()`; 11 listed quests' saved Enums by step order, highest wins (`CoopQuests`, [flags.md](flags.md#threads-of-time-issue-193)); code `coop_quests.cpp` | live; late joiner by the host's table | unit | Before (issue 193): the second player never saw the owl, so the tab stayed shut; quests were each game's own | **P1** COVERED (not seen in a game) |
| Time of day | `TIME_OF_DAY` (host's clock; a play-test `settime` opens every game's clock gate, flag bit 2, issue 385); code `coop_time_sync.cpp:28` | live | game | - | P3 |
| Song events (Zelda's Lullaby doors, Sun's Song, Song of Storms well) | none, unless the result is a flag | ? | - | The door a song opened in A stays in B | P2 |
| Emotes and pings (`/wave`, `/here`, `/emote <name>`) | `EMOTE` (615), one-shot, relayed to the others, never kept; the puppet holds the game's own gesture animation and sound ([puppet.md](puppet.md#emotes)) | live | unit tests (codec, server relay, hold rules) | A gesture not seen, or a call not heard; a late joiner gets nothing on purpose | P3 |
| Shops (stock sold out) | none; a bought Deku Shield reaches everyone (max, issue 130), a lost one is bought again by that player | - | - | - | P2 |

## Heroes vs Villains (a host setting, [heroes-villains.md](heroes-villains.md))

| What | Path | Proven |
|---|---|---|
| Sides and rounds | the server decides; `SIDE_PICK`, `SIDE_STATE`, `ROUND_STATE` | unit tests only |
| Possessing an enemy | server rules and `POSSESS_ASK` / `POSSESS_STATE`; the Villain's game hides the enemy and makes `CoopFormVillain_<X>` at its place; the other games hide their copy by object id (`coop_heroes_villains_game.cpp`) | unit tests only |

## Per-player state (not shared on purpose)

Position, life (except the max), magic, rupee count, what is in the hands and on the buttons, bottles' contents, equipped gear, the camera, Navi's hints, "in battle", the Lens of Truth, which room a player is in, one-way rides. Minigames played alone: the Scrub Brothers' order (issue 149) and the fishing pond (issue 151: the owner, the rod, the catch record `MiniGame_Fishing_RecordFishSize_Child`/`_Adult` and the tutorial flags); only their prizes are shared (the pond's fish and the cast lures are shared since fishing-2, items.md). These rows must stay per player; a fix must not share them. Character Select voices: each PC builds them from its own game ([puppet.md](puppet.md)); only the pick is shared, through the look.

**Race mode** (a host setting, [world.md](world.md) "Race mode"): every row above but the players' own (puppets, looks, chat, voice, PvP, down but not out) is not shared, on both sides and at the server (`coop::protocol::race_private`). A new row that shares the world adds its messages there.

## P1 list

The P1 rows marked UNKNOWN, each settled by one two-player check:

1. Water Temple: B in the main hall while A changes the level.
2. A flag-only piece (Water Temple plane or waterfall, Forest room 7 elevator) changes while B is in the room.
3. A locked door A opens with B far away: B gets through.
4. A hold switch A stands on: B's door opens and stays open.
5. A silver rupee room split between two players: the door opens in both games.
6. A Song of Time block A moves with B in the room.

## Softlock

Branch `softlock-audit`: every way co-op could leave a player unable to go on, and whether the code on main handles it. Read from the code, the docs and the romfs (`Product.111` dump: `Logic/*.ainb`, `AI/*.ainb`, `Event/EventFlow`, `Banc/*`, `GameData/GameDataList`); nothing here was run.

How the game keeps progress, in short: items are shared by rule ([items.md](items.md)); a dungeon's rooms are named saved flags (reset type 8) and placement keys (reset type 24), shared by [dungeon.md](dungeon.md)'s lists; chests and one-time pickups everywhere are keys ([items.md](items.md), "Chests"). **Overworld story flags are shared** (issue 173): the story scenes seen and the gates they open follow the host's save ([flags.md](flags.md#story-and-cutscenes-issue-173)); scenes inside dungeons, time travel and bosses stay each game's own.

Status: **Fixed** (on main, or in this branch), **OK** (the rules already cover it; the reason is given), **P1** (can block a player; to do), **P2** (can annoy or cost time, no hard block), **Check** (needs a run to know).

### Dungeons

| # | Case | Status | Why / what to do |
|---|---|---|---|
| D1 | Room state the dungeon list missed: 20 Jabu-Jabu flags spelt `Insidejabujabu_` (rooms cleared, the Room 7 switches and gates, the Room 12 chest gimmick), `Firetemple_`/`Foresttemple_SongOfTimeBlock_A_01_Disappearance`, the enemies-beaten and torch shutters `Gimmick_DefeatEnemy_Open_{DodongoCave,FireTemple,ForestTemple}_*`, `Gimmick_DeleteFire_FireTemple` | **Fixed (this branch)** | The scan took names that start with the dungeon's exact spelling. Enemies are shared and die once in every game, so a room whose shutter opens on "all enemies beaten" never opened for the second player: their enemies were already gone. 26 flags added to `coop_dungeon.cpp`. Left out after review: the Room 7 area sensors (`…_InsideArea`, `…_NearTheSwitch*`, set both ways from where a player or Ruto is), `…_OnlyLinkOrLuto` (Ruto), two-way state (D8), the Spirit Temple stone tablets (what Link reads). Second pass, 17 more: the Fire Temple's Goron cell shutters `Npc_Goron_0NN_ShutterisOpen` (9, in the scene's `PlgGdTable`) and 8 dungeon gimmick scenes (D14). 1,014 flags in all. **Check:** Jabu's Room 17 stone switch `InsidejaubjabuBelly_gimic_switchOn_Stone` (0x6fd2e588) is left out: its step-switch graph has set-true and set-false nodes, so it may go back to 0 when the stone leaves the switch (in-game check 8). |
| D2 | Small key spent twice for one door: both players open the same locked door before the other's break arrives | **Fixed (branch `locked-doors`)** | The lock is shared as a kept `WORLD_BREAK`. A lock another game opened is not deleted while our Link is within 2.5 m; if our player opens it anyway, our second key is given back. Two breaks at once: the server passes on both and the higher player number gives its key back. One key per door for the group ([dungeon.md](dungeon.md), "Locked doors"). Unit tests; in-game check 7. |
| D3 | A locked door opened in one game stays locked in the other while the key is spent for both | **Fixed (branch `locked-doors`), check** | The lock's "open" is a bool its AI makes from the placement, not found statically. So the lock actor itself is shared: opened in one game, it is deleted in the others (at once for a room loaded later, a late joiner too), and the server keeps that for the session. Not known until a run: that the door opens with its lock deleted (in-game check 7). If not, the run's `LICHII_COOP_DEBUG_FLAGS` lines while opening one show the bool to share (check 6). | **door-unlock (2026-11-12, after a live report of exactly this):** the lock is no longer deleted by default; it stays, and a player standing at it for 1 s is lent one key and opens it as the first player did (the lent key is that door's one spend; unused, it is taken back). Unit tests; runs `lock-open` show the break sent and received, not yet a second player through the door. |
| D4 | Key chest opened by both at once (the near rule leaves a chest loaded beside a player) | **Check** | Two +1 for one key: more keys, never fewer, so no block. deku-softlock check 5. |
| D5 | Loose Shadow Temple small key (no key of its own) taken in both games | **OK** | Two +1: a spare key, no block. |
| D6 | Enemy-counter rooms | **OK** | The 51 `Obj_EnemyCounter_*` keys and the `…_Clear`/`…_Cleared` flags are shared; D1 adds the misspelt and `Gimmick_` ones. |
| D7 | One-way rides (Shadow Temple boat, Forest Temple room spins) | **OK** | Left out of the list on purpose: each player rides their own. The Forest Temple room 11 elevator is no one-way ride and its start is shared (audit-census-flags-dungeons). |
| D8 | Water Temple water level changed by one player while the other is elsewhere; also Jabu-Jabu's Room 14 water (`Gimmick_Insidejabujabu_Updown_MoveWater`, `…_down_MoveWater`: shared since fable-g3-objects, [dungeon.md](dungeon.md) "Movers with a group flag") and the Water Temple torch shutters (`Gimmick_Ignition_Open_WaterTemple_01`/`02`), which torches set both ways and which are not shared | **P2** | Live, last write wins. A player can find the water at another height and must go to a level switch. No hard block known (the three switches are reachable at each level in the original), but it can cost time. Players should agree before playing Zelda's Lullaby at a switch. |
| D9 | Boss beaten in one game; the other enters the boss room later; the blue warp, the medallion and its flags | **OK, with a check** | A boss's end state is its own scene, `HavePlayedEvent.Dm_<dungeon>_BossOut` (and `Gohma_DefeatBoss`, `Morpha_DeleteWater`), per game; only the heart container key and a few room flags are shared. With boss-walkout every player in the dungeon is in the fight, sees the death and plays their own `BossOut`, warp and medallion scene, so each game sets its own story flags; the medallion item is shared anyway. Sharing a boss's defeat flag alone was left out on purpose: a game with the boss marked dead but no `BossOut` played may not make the warp, and the room has no other exit. **G2 (#241):** after the group's boss death a game that did not see it die (a player elsewhere, or not yet joined) gets the boss's whole beaten set, generated from the romfs (defeat flags, `BossIn`/`BossOut`/death setting played, the quest's step), one way and only outside the boss's dungeon scene, so the room loads as a beaten save's: no boss, the warp ([dungeons-boss.md](dungeons-boss.md#beaten-by-the-group-g2-player-report-241)). Check 4. |
| D10 | Push blocks needed to go on (Forest Temple, Kakariko well, Spirit Temple) | **Check** | `WORLD_MOVE`/`WORLD_PLACE` move them live (seen moving in both games in a player test, issue 147; the later snap-back fix not run). [world.md](world.md) check 4: B can push the block afterwards. |
| D11 | Things removed from the other game when taken | **OK** | `CoopObjects::RemovedWhenTaken` takes only things that go away (chests, pickups, webs, red ice, cracked walls, broken rocks, the Deku Tree's falling floors); counters, hammer pillars and the Shadow Temple's falling floor stay. |
| D12 | Gerudo Fortress: the cells | **Shared (player report 99)** | The rescue is shared progress, like the Door of Time (`lichii/hook/coop_story.cpp`): per cell the guard beaten (`GerudoFortress_DestroyGerudoThief_*`), the cell key taken (`IsGet_SmallKey_GerudoFortress.SmallKey01`–`04`), the cell opened (`GerudoFortress_Saved_*`; the chain lock is a shared world break), the carpenter freed and gone (`GerudoFortress_IsAfterHelpCarpenter_*`, `GerudoFortress_WarpPoint01`–`04_ClearEvent`). Before, only the guard beaten was: a guest whose host got there first had no guard, the carpenter's thank-you talk, a free key and a carpenter still in a shut cell. `DungeonInfo.GerudoFortress.SmallKeyNum` stays a shared count, so the 4 keys open the 4 cells for everyone. Each game's own: what makes the guard (`Found_*`, `GerudoFortress_AppearGerudoThief_*`, `CloseShutter_*`), so a player there before the guard is beaten fights it in their own game. The membership card was shared already. Row 333: the fortress also counts its rescues in a saved Int of each game (`GerudoFortress_Meet_FourCarpenter_NumOfCarpenterHelped`, and `_02` counting down from 4; the card scene `Meet_FourCarpenter_ClearEvent` plays only when that game's count passes 3), which a rescue in another game never added: with the rescues split, nobody got the card or SageOfSpirit Step02. Each game's two Ints now follow the shared rescues (`lichii/hook/coop_carpenters.h`, outside events), and a save already stuck (all four freed, the card scene never played) is given the card Gerudo's place and the card scene once its Link has been in the fortress 90 s out of events, asked again every 90 s while it stays unplayed (an ask that could not start in time is dropped by the requester). The guard itself: while one player fights it, the others near the cell see a copy of it (late encounters, docs/objects.md), not an empty cell. Not run in a game. |
| D14 | Dungeon rooms whose end state is a `Dm_` scene the room's logic reads (Dodongo's broken stair `Dm_DodongoCave_0010`, the Fire Temple hammer stair `Dm_FireTemple_0029`, Forest Room 16 `Dm_ForestTemple_0010`/`0014`, Water Room 17's pond `Dm_WaterTemple_0010`/`0015`, Ganon's Castle lift rock `Dm_InsideGanonCastle_0035` and tower barrier and floor `0090`) | **Fixed (this branch)** | The issue 129 ladder case again: the trigger was shared, the scene was not, so the second game's room never reached its end state (the last one would keep the tower shut). Their played events are now shared. Left out: `Dm_ForestTemple_0007` (the twisting corridor, one-way), `Dm_WaterTemple_0022` (read with the Longshot in the main room; not known what it is), `Dm_Deku_BossIn` (the boss rule). |
| D13 | Ammo for items shared without it (sticks, seeds, nuts, bombs, arrows) | **Fixed (main)** | #128 / #138: capacity with the item, the mend after a load. |

### Items, trades and bottles

| # | Case | Status | Why / what to do |
|---|---|---|---|
| I1 | Ruto's letter | **Fixed (items-share, issue 58)** | Bottle contents are per player, so the letter's bottle reached the others empty, and in a randomizer seed the only letter is in a shared chest: King Zora (per game) never moved for them. `IsGet.Item_Bottle_Letter` is shared now, and a player whose own King Zora has not moved gets the letter in their first empty bottle ([items.md](items.md), "The letters"). |
| I2 | Fish, Blue Fire, bugs and other bottle contents needed to go on (Jabu-Jabu, Zora's Domain ice, the Ice Cavern) | **OK** | Per player, and every source can be used again. |
| I3 | Trade sequence items (mirror rule): one player hands an item over and it is gone for everyone | **P2** | Optional quests (Biggoron's Sword, masks). A player halfway through loses their step. Later: share the trade step too, or make the trade items per player. |
| I4 | Zelda's Letter, Ocarina of Time, songs, stones and medallions | **OK** | Shared items let the other player do the per-game event themselves (Kakariko gate, Temple of Time door) or skip it. |
| I5 | Deku Shield bought once for everyone (#130) | **P2** | Shared again (max, branch shop-shield-2; items-progress had made it per player); the shop opens for every player (quest catch-up); autotest `shop-buy`. |
| I6 | Keys and dungeon items with a join at another save point | **P2** | A late joiner takes the host's totals. A key the joiner's save had in hand but the host's did not is lost to the joiner; the chest it came from stays open in the joiner's game but closed in the host's, so the host player can take it again for both. Advice: join with saves from the same point. |
| I7 | Business Scrubs' one-time sales (nut bag, stick bag, two heart pieces; the randomizer's grotto rear and Jabu-Jabu scrubs) bought again by a second player | **Fixed (branch `scrub-sale`)** | The sale's saved Bool was each game's own while the item it gives is shared, so the scrub stayed in the other games: a second bag step or heart piece. The six Bools are shared one way, held while that scrub is bound into an event of ours (any distance), our Link is within 11 m of it (its Alert reach + 1 m) or in an event ([items.md](items.md), "One-time sales"). Unit tests; not run in a game. |

### Story, time travel, saves

| # | Case | Status | Why / what to do |
|---|---|---|---|
| S1 | Story scenes (Deku Tree, Zelda, Darunia, King Zora, Gerudo carpenters, sages) | **Shared (issue 173)** | The overworld's story scenes are shared from the host's save (`lichii/hook/coop_story.cpp`, [flags.md](flags.md#story-and-cutscenes-issue-173)): one player seeing a scene counts for everyone. Still each game's own: the opening of a new game, time travel, the Chamber of Sages (the first sword pull, the sages' awakenings), scenes inside dungeons, bosses (D9), talks. |
| S2 | One player adult, one child | **OK** | Shared flags belong to scenes; a child cannot be in an adult-only room. Small keys and dungeon flags are the same for both ages, as in one save. The Master Sword and time travel are per game. |
| S3 | Ganon's Castle escape and the last fights | **Check** | The escape flags (`EscapeFromCrumblingGanonCastle_*`) are per game; Ganondorf is one boss for all ([dungeons-boss.md](dungeons-boss.md)). Check what a second player inside the castle sees when the first beats Ganondorf. Zelda in the escape is each game's own (row 214, `IsOwnFollower`, [objects.md](objects.md) "Followers"): she waits for that game's Link. |
| S4 | Saves loaded at different points | **P2** | The joiner gets the host's table (`FLAG_SNAPSHOT`); its own 1s that the host has at 0 stay in its game and do not cross until they change. See I6. |
| S6 | Story gates: a scene or flag that the overworld's placements or field logic read (the forest-exit wall, Mido, Jabu-Jabu's mouth, Kakariko's well, Lake Hylia's ice, the Death Mountain gate) | **Shared (issue 173)** | Before, each was the scene of an event the other player could still play, but a guest behind the host kept the forest-exit wall (issue 173). The gates' flags (`Presence` in the Banc files) and the scenes are now shared, so the host's save opens them in every game. |
| S5 | Overworld entrances that need a per-game action (Kakariko well drained, the graveyard's Shadow Temple entrance `GraveYard_Field_ShadowTemple_ShutterOpen`, the Gerudo Valley bridge) | **OK** | Each player can do them: the songs, Din's Fire and the card are shared. |

### Softlock rows on `dev`

The code behind each row above and its proof (2026-12-13).

| # | Code on `dev` | Proof | Mark |
|---|---|---|---|
| D1 | `coop_dungeon.cpp:90` | unit | COVERED |
| D2 | `coop_world.cpp:950`, `coop/host/src/flag_watcher.cpp:1871` | unit | COVERED |
| D3 | `coop_dungeon.cpp:1907`, `coop_world.cpp:1012` | unit | UNKNOWN (Locked doors row) |
| D4 | `coop_chests.cpp` | unit | COVERED (more keys, never fewer) |
| D5 | `coop_world.cpp:183` | unit | COVERED (BACKLOG fix-small-key-edges) |
| D6 | `coop_dungeon.cpp:1102`, `coop_event_result.cpp:822` | unit | COVERED |
| D7 | `coop_dungeon.cpp` (rides left out) | - | COVERED |
| D8 | `coop_dungeon.cpp:942` | unit | COVERED (P2) |
| D9 | `coop_boss_beaten.cpp` | unit | COVERED |
| D10 | `coop_world.cpp:164`, `:1413` | game (push seen in both games) | COVERED |
| D11 | `coop_objects_sync.cpp:102` | unit | COVERED |
| D12 | `coop_carpenters.h:56`, `coop_story.cpp` | unit | COVERED (not seen in a game) |
| D13 | `coop/host/src/game_items.cpp:17` | game | COVERED |
| D14 | `coop_dungeon.cpp:90`, `coop_event_result.cpp` | unit | COVERED |
| I1 | `coop/host/src/game_items.cpp:52` | unit | COVERED |
| I2 | per player by design | - | COVERED |
| I3 | per step ([items.md](items.md)) | - | P2, open |
| I4 | `coop/host/src/game_items.cpp:17` | game | COVERED |
| I5 | `coop/host/src/game_items.cpp:17` | unit | COVERED |
| I6 | a guest plays from the host's save ([flags.md](flags.md)) | game | COVERED |
| I7 | `coop_scrub_sale.h:72` | unit | COVERED |
| S1 | `coop_story.cpp:329` | unit | COVERED |
| S2 | - | - | COVERED |
| S3 | `coop_boss.cpp`; escape flags stay per game | - | UNKNOWN: B inside the castle when A beats Ganondorf |
| S4 | `server/session.cpp:859` (flag snapshot) | unit | P2, open |
| S5 | `coop_story.cpp:439` | unit | COVERED |
| S6 | `coop_story.cpp:439` | unit | COVERED |

### In-game checks (integrator)

1. Jabu-Jabu (D1): A beats a room's enemies (Room 1 or Room 5). B, in the same room or entering after: the shutter is open. B's log (`LICHII_COOP_DEBUG_FLAGS=1`): `bool 0x2ea0d05d 0 -> 1` (`Insidejabujabu_Room1_Cleared`) or `0x695a1137` (Room 5). Dodongo's Cavern `Gimmick_DefeatEnemy_Open_DodongoCave_01` (`0xdba3c3ef`): the same.
2. Locked door (D3): Water Temple or Fire Temple, both with one key. A opens a locked door. On B's screen the door opens (or is open when B comes), and B's key count drops by 1 only. If B's door stays locked: report the room; that dungeon's lock flag must be found (P1).
3. Same door at once (D2): both stand at a locked door with one key; both press open within a second. Read `DungeonInfo.<dungeon>.SmallKeyNum` in both logs: it must drop by 1. If by 2: D2 is real (P1).
4. Boss room late (D9, G2): A beats Gohma while B is outside the Deku Tree. B goes to the boss room later: no Gohma, the warp is there and takes B out (B's log: `coop: boss: Queen Gohma was beaten by the group, not in this game: ...`); B reloads: still beaten. (With the walk-in, B was pulled in and saw the death.) Either way B is never in a boss room without a way out.
5. Room gimmick scenes (D14): A drops Dodongo's Cavern's stair (or clears the Water Temple Room 17 pond). B's log: `bool 0x<hash of HavePlayedEvent.Dm_DodongoCave_0010> 0 -> 1`. B's stair is down, live or after re-entering the room (say which).
7. Locked doors (D2, D3), Water or Fire Temple, both with the same key count. (a) A opens a locked door with B more than 3 m away: B's log `world: <hash> Obj_DoorChainLock_A_01 broken by another player`, B's lock goes, **B can walk through the door**, B's key count dropped by 1 only. (b) Both stand at the next locked door; B waits by it while A opens it, then B presses open too (or both press at once): one log has `one key back` and `coop: doors: small key … given back`, and both games end with the count down by 1 only. (c) Both leave the dungeon and come back: the opened doors stay open in both. Since `door-unlock` (and the delete's removal, row 73 phase 2): B's lock stays, B walks up to it, the log has `one key lent to open it`, B opens it with A and walks through, then `lock opened here with the lent key`, and both counts end down by 1 only (scenario `lock-open`).
8. Jabu-Jabu Room 17 stone switch (D1, Check), `LICHII_COOP_DEBUG_FLAGS=1` on A: A puts the stone on the switch, then takes it off or leaves the room. Copy A's `bool 0x6fd2e588` lines. Only `0 -> 1` and never back to 0: one-way, it can be shared. Back to 0: it stays per player.
6. Lock flag hunt (D3, only if 7a fails): `LICHII_COOP_DEBUG_FLAGS=1` in A only. A opens one locked door in the Water or Shadow Temple. Copy every `bool …` and `key64 …` line logged within 2 s of the door opening into the report, so the lock's flag can be added for all doors.

## Added for protocol 10

Merged into `integrate-p11`, with unit tests and review. None of it is proven in the game yet: the combined autotest run of that branch is the proof, and each fix branch's rows above get their **Proven** column from that run. Details are in each branch's commits and the topic docs.

| What | Issues | Branch |
|---|---|---|
| Enemy sharing fixes: owner, life, hits | #105 #132 #133 | enemy-sync-3 |
| Enemy shots: every game shows the owner's shot | #189 | enemy-shots |
| Enemy drops | #101 #102 | enemy-drops |
| Where shots land (spark, sound) | #166 | shot-impacts |
| Deku Scrubs; their talk and sales | #149, #144 | deku-scrubs, scrub-talk, scrub-near, scrub-near2 |
| Signs, rocks and more world objects | #84 #90, #146 #147 #171 | world-breakables, world-objects-2 |
| Guards and town soldiers | #191 | guard-sync |
| Boss targets, boss walk-in, Gohma and its larvae | #124 #150 #157, #148, #178 | boss-targets, boss-movein-2, gohma-sync |
| Dungeon events started in one game play live in the others (lifts, ladder) | #176 #196 | deku-dungeon-2 |
| Story cutscenes play in every game near the player who started one | | shared-cutscenes |
| Chests opened elsewhere show open | #195 | chest-sync-2 |
| Gold Skulltula tokens, the Deku Shield, the ocarina | #89 #130, #190 | items-sync, ocarina-use |
| Story scenes, quest steps, time of day, cutscene positions | #173 #192, #193, #194 | time-story, threads-of-time, cutscene-snap |
| Fishing: two players at once, each with their own catch | #151 | fishing-3 |
| Riding Epona | #199 | epona-ride |
| Each player's Epona in their colours: coat, mane and tail, saddle, eyes ([puppet.md](puppet.md#your-eponas-colours)) | | horse-custom |
| NPCs' moves copied from one game | #200 | npc-anim |
| Navi in the right room | #145 | navi-room-2 |
| A guest's save load no longer resets the host's world | #159 | world-reset |
| PvP, off by default ([play-online.md](play-online.md#pvp-players-hurting-each-other)) | | pvp |

## How to keep this page

A fix branch changes its rows: Path, Live, Proven (with the run, once integrate-p8 has run it) and P. It adds a row for any actor class it finds that is missing here. Keep the P1 list in step.

**The play-test reads this page.** `tools/autotest/desync_check.py` (through `tools/autotest/sync_rows.py`) reads every table that has a `Path` column, a `Live` column and a column whose header starts with `Actors`, to say what each actor of two games' checkpoints may differ in. So: write actor names in backticks in that column (a glob with `*` is fine; text outside backticks is never read); the Live cell starts with `live`, `reload`, `?` or `-` and has one value only (a split like `? / -` is two rows); a Path that starts with `none` means not shared; put a glob on one row only unless the rows really are the same class (`tools/autotest/tests/test_desync_check.py` lists the ones that are on two rows now and fails on a new one). An actor with no row is "not compared" in the report.
