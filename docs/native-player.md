# The other player's Link as a real second Player

Status: OFF by default in the 0.13.0 kit (native-off-0130: with it on, co-op talk and chests can fail; the kit's
`coop-options.ini` line is `LICHII_COOP_NATIVE_PLAYER=0`, 1 turns it on). Before that: ON by default (owner 11-29: every working feature ships on; `LICHII_COOP_NATIVE_PLAYER=0`
in coop-options.ini turns it off). Movement only (no button reaches a copy; sword, items and shots are shown by
the puppet it hands over to: native-look-0121). Where it runs: Hookshot
(patch 0017's input wraps), for players with Link's own look only; the puppet from the puppet pack
(docs/puppet.md) stays for everyone else, on the emulator, and for the whole session after any failure.
The wider plan (bodies, lifting, bombs changing hands, PvP on real bodies) and how this real-Player
track fits in it: [native-puppets.md](native-puppets.md).

## Why

Today another player is a stripped copy of Link from a pack made on each player's PC, posed from
outside (about 300 bones, 30 times a second, about 160 KB/s for each player). The target is the
game's own `Player_Child` / `Player_Adult`, created by the game's own create path and run by the
game's own player code from the other player's buttons and sticks, with the position corrected.
Animation, equipment, items in hand, the Ocarina and riding then come from the game itself, and a
player sends tens of bytes a frame, which is what 16 players need.

## What is known (read from the game's code, build e0f3ccfa; not yet run)

- **Who "the player" is.** The game's own lookup (main+0x37cca0, 15 callers) reads the player
  preload lists, not a name: a Player made later by a direct create request is in none of the
  records, so the camera, the HUD and the save code keep finding the local Link.
- **No "active player" global.** The three globals the Player code writes (GOT 0x4c7e838,
  0x4c7eb20, 0x4c838a0) are type-information statics filled once behind a guard. Nothing to hook.
- **Where the Player REALLY reads the pad (rows 368/369, proven in game: the first reading below was wrong).**
  One function, main+0x574ab0, the Player component's input step (one caller main+0x4b71c0, from the actor's
  update; x19 = the component, its actor at `[x19+0x18]`). getController("Player") and the input-off check are
  inlined there and controller 0 is hard-coded, so the wraps 16-19 below never run (a counter at every wrap: 0
  calls while Link walked) and every Player, a copy too, read controller 0: a copy walked with our Link and fired
  its slingshot from our buttons (owner rc15). Patch 0017 r2 adds four sites there (nx2/coop_player_wraps.py
  PAD_SITES, ids 20-23, C after an instruction): 20 the final button words (w10 pressed, w9 held, w8 released),
  21 the final sticks (s0/s1 the move stick, s12/s11 the other), 22/23 the input-off set (x9) before each read.
  The module (CoopPlayerInput::Wraps::PadSite) keeps our Link's values for the others and gives a copy its
  player's move stick only (no button, no camera stick); every other Player that is not ours gets 0, an extra local
  co-op player its own controller k. The native player turns on only once our Link ran through the sites.
- **The first reading (wrong for this game, kept for the record).** Two functions, each with one caller:
  - buttons: main+0x279ce80(out), called from the node update main+0x279cda0;
  - sticks: main+0x279e2c0(out), called from main+0x279e1e0 (`ExecutePlayerCalcStick`).

  Both ask the controller manager (`[[GOT 0x4c7ef30]]`) for controller 0 through
  main+0x3b25e00(manager, index 0, hash of "Player") and copy from it: held, pressed and released
  button words at +0x8, +0xc and +0x114, the sticks at +0x128 and +0x120. In both callers x19 is
  the AI node, and the node's actor is `[[[node+8]+8]+0x1f0]`. Both skip the read when
  main+0x3025850 says input is off.
- So a second Player made with nothing else changed reads controller 0: it would move with the
  local Link. The input has to be given per actor at those two functions.

## Steps

1. **A second Player, left alone** (`LICHII_COOP_NATIVE_PLAYER=1`, with `LICHII_COOP_TEST_PUPPET=1`
   for one beside you without a second game). The Director creates `Player_<Age>` as it creates the
   pack puppet and then makes no call and no write on it. The log line `native player: second ...`
   says once a second (on a change) or every 5 s: its state and place, its Player, Life and Physics
   components, who the game's own lookup says the player is, whether the second one moved and
   whether it moved with the local Link, and the size of the preload lists. This run answers what
   breaks: camera, HUD, saving, input.
2. **Its own input.** Two rows in the function-wrap list of the world hooks (Hookshot patch 0017 in this repo, the draft 0010 renumbered,
   wrap ids 16 and 17) at the two functions above. On the sending game the wrap copies what the game
   read for the local Link; on the receiving game it fills the same bytes in for the second Player
   and skips the controller read. One game build, with the next batch of hooks.
3. **Correction.** Position, rotation and the few states that must not drift, set through the
   game's own setters.
4. **The switch.** The puppet code uses the real Player when it is proven, the pack puppet stays as
   the fallback.
5. **Numbers** for 16 players.

## What a copy is given (row 11, P6)

- **Only the move stick.** The buttons' read (main+0x279ce80) fills three words from the controller
  (sead-style ControllerBase update, main+0x3483680 and main+0x36a228: hold at +0x114 is set, then
  +8 = hold & ~previous, +0xc = previous & ~hold): out+0x18 the buttons **pressed** this frame (from
  +8), out+0x1a those **held** (from +0x114), out+0x1c those **released** (from +0xc). The bit
  order is in `coop_player_input.h`; which pad button each bit is was not proven in a game, so no
  button is passed on: pressed, held and released are 0 for a copy, sent and received
  (`CoopPlayerInput::MovementOnly`, `tests/lichii/native_input_test.cpp`); `Wraps::Receive`, the only way into a
  copy's queue, applies it again as the last guard (`tests/lichii/player_input_test.cpp`: every bit, through the wraps). A copy can therefore not
  open a door, start a talk, play the Ocarina or use an item of the viewer's save. It walks, runs,
  and jumps off ledges by itself (the game's own jumps come from the stick); sword swings, rolls,
  items and targeting are not shown on it yet.
- **Never the camera stick**, and the local game's menus or events do not stop it (wrap 18).
- **Only where the real Player shows them as they are** (`Planner::NativeShows`): no character,
  colour, tunic or look copy of their own, shown and not riding, not
  held by our Link, and not in a scene with stealth guards (the quiet copy). In PvP on real bodies (on by default
  since 024be2c80) the real Player is its PvP twin `CoopNative_<Age>_Pvp` (tools/puppet_pack/native_copy.py: the
  player's Tgt sensor and contact collection, damage rates and a LockOn/AutoAim sender, like the puppet's `_Pvp`
  copy), so it is hit, locked on to and shielded as that copy; a pack without the twins keeps a PvP player on the
  puppet's `_Pvp` copy (`CoopPuppet::NativePvpCopies`). Everyone else: the
  usual puppet. A hold (their cutscene), our cutscene or a ride does not swap it for the usual puppet: the real
  Player is kept (`Planner::NativeKept`), parked out of sight while their donor shows it, as for an action below
  (rc4 tour: the swap deleted and made the copy again on every short event, ~20 times at the Kakariko gate). A
  shown real Player is their shown copy in `LiveMask` (the fairy, the name tag), as a drawn puppet is.
- **Kept on their place** (row 405, `coop_native_keep.h`): the stick moves a shown real Player, and each frame it is
  also nudged on the ground plane toward their place (taken to the frame by its velocity) once it is more than
  0.3 m off, at most 4 m/s, so a drift never adds up. Before, nothing was done until it was 1.5 m off, then it was
  put there in one frame (owner rc7: "desynced for a little bit then syncs back ... teleported"). Past 1.5 m (in
  space) it waits (design-native-keep-patience-0142): the nudge goes on and it is put there only once the gap has
  stayed past 1.5 m for 0.6 s (another floor, a body that does not follow), or at once past 6 m (a warp, a lost
  second). 5 put-backs in a row with no frame under 1.5 m between them: it does not follow its player's input.
  Proof line every 5 s while anything was done: `real Player kept on their place: N of M frames nudged (ground gap
  max X m), K waited, J closed by themselves, P put there at once (max Y m; W after a wait)`.
- **Whose body is shown** (row 431, owner rc0130: "puppet poses/animations only sync once I get really close"): the
  real Player shows no bones of its player (it plays the game's own stand and walk from their move stick, facing its
  own way), their look donor takes them all, and the donor stood in only for an action or within 2 m of our Link
  (`Planner::kLiftNearM`, the lift ring). While a player's body poses come (`CoopPose::Comes`) their donor is the
  body shown at any distance; the real Player stays kept, parked, and is the body shown only while it holds (an
  object, a bomb, a player) or when no pose comes. A Character Select character follows the same rules while its
  player's poses are of the body shown (`CoopPose::Fits`, docs/puppet.md "Pose copy"); else its real Player is shown.
- **Per-session fallback** (logged once, `coop: native player:`): a create that never came, a
  missing component, the game taking it for its own player, an actor class without the known
  setter, or 90 frames in a row put back on its player's place -> every copy is the usual puppet
  until the next session.
- **Not covered by the mask** (owner's rc check): what a real Player does by touching things with
  its body in the viewer's game (pushing a block, stepping on a floor switch, walking over a rupee
  or a heart) is not known.

## World effects (read from the game's code, build e0f3ccfa; not run in a game)

How the game decides "this actor is the player" in each place a copy could reach, and whether a copy
(a second real `Player_<Age>`) passes. Read with the tools in `reports/native-player-re-tools/` on
`dump/main.plain`; addresses are main+.

**1. The player lookup (main+0x37cca0): a copy never passes.** All 15 calls (13 functions) first ask
an object for the player manager component (a type cast with the type at GOT 0x4c7f8a0), then take
the handle it keeps at +0x40 or +0x50 (else the empty handle main+0x4e23d08). Those are the preload
records, so the answer is the local Link only. Known callers: 0x32a4c40 (map/HUD player position,
docs/addresses.md `kGameUiPosition`); 0x2a38150 / 0x2a38810 / 0x2a38b30 / 0x2a38e50 (the event
queries `QueryIsPlayerAbyssForEvent`, `...Child`, `...InHidingHole`, `...OnGroundForEvent`,
`...RagdollStableForEvent`, `...RagollDeadDownForEvent`); 0x37c920 (reads the Player component of the
answer). Unnamed: 0x71e6d0, 0x944cf0, 0x945220, 0x2728230, 0x282e980, 0x28c2fa0, 0x323c580 (two
calls), 0x32b32f8. Every one of these sees only our Link, so nothing is needed there.

**2. "Has a Player component": a copy passes.** The Player component sits at component table
(actor +0x270) +0x358; its type is GOT 0x4c83d50 (its own type test main+0x2e811e0). A puppet has
no such component, a real Player has. The plain test `[[actor+0x270]+0x358] != 0` appears in 929
functions, nearly all the Player's own code acting on itself (a copy running its own code is
wanted). The ones that test ANOTHER actor (the one touching, standing on or hit by the asker) are
where a copy acts as the player in the viewer's world:

| Where (load) | Game query | What it means for a copy |
| --- | --- | --- |
| 0x2aad4d4 in 0x2aad3a0 | `QueryPhysicsContactPlayer` (vtable slot main+0x4ad3fc0) | anything that asks "is the player touching me" fires for a copy |
| 0x2a0be38 in 0x2a0bcf0 | `QueryGetContactPlayerFallHeight` (+ `QueryGetContactPlayerActor`, 0x2a0bd4c via 0x2d0d540) | the asker gets the copy as "the contacting player" |
| 0x2a2c054 in 0x2a2bf20 | `QueryIsContactPlayerEquipBoots` | iron/hover boot checks on contact read the copy |
| 0x2ac967c in 0x2ac9460 | `QueryPotContactRollingPlayer` | a copy rolling into a pot counts |
| 0x2ae9cfc in 0x2ae9af0 | `QueryStepSwitchIsOnAffectObject`, `...IsOnAmosStatue` | floor/step switches: a copy standing on one presses it |

Each site has the same shape: `ldr x8,[x?,#0x270]` then `ldr Xd,[x8,#0x358]` (Xd = x8, x9). The
getter main+0xfe4370 (30 callers, 26 of them the small field getters main+0x2d0d4c0..0x2d0d8a0) and
main+0x2d0d540 cast that component to the Player type for reading its fields.

**3. Physics layer queries: a copy passes if its body is on the player's layer.** main+0x27ddcd0
sets up a shape query with a layer number in w3; `QueryPhysicsCheckContactPlayer` (0x2aac540) and
`QueryCrazyFloorTileHitPlayer` ask layer 14. The layer names are in the game's data, not in main,
so "14 = the player's body layer" is inferred from the query names, not proven.

**4. Not found by reading main.** Exits / loading zones (no query is named for them;
`IsSceneChangeArea` is a projectile setting), picking up rupees/hearts/items into the save, enemy
targeting (`PerceptionFilterPlayerOnly` has no code reference: the filter is chosen by data) and
damage/death. In this engine these are most likely physics sensors filtered by layer (3) plus a
component test (2), but that is unproven.

### Guard plan (so a copy fails all of the above)

- **G1, per-site guard (covers 2): built (patch 0053).** `nx2/coop_native_guard.py` puts Lifter.unless
  (patch 0023's mechanism) on the five `ldr Xd,[x8,#0x358]` loads (words + the word before each + build id
  checked): with a real base the load gives 0 when `host/coop_native_guard.c`'s `hos_coop_native_copy`
  finds x8 in the module's list, else the game's word. The list (`lichii/hook/coop_native_guard.h`, export
  `hos_coop_native_copies`, `hos_coop_native_guard.h`): one word per player 1-16, a remote copy's component
  table, set by the Director while the copy is present (never a local co-op player's copy, never our
  Link's table), cleared by the native player's frame for every player with no live copy and all at once
  when the switch is off. Tests: tests/lichii/native_guard_test.cpp (the list), module_test (the patch),
  tools/hookshot/tests/test_native_guard.py (install rules, the words, the guard's C compiled).
  Not covered by G1: QueryStepSwitchIsOnAmosStatue's second test, `[x8,#0x380]` (slot 112, read right
  after the guarded load): a copy counts there only if Player_<Age> has that component (not read).
- **G2, the copy is its own actor, `CoopNative_<Age>`: built (tools/puppet_pack/native_copy.py).** The pack
  builder makes it from the romfs's own `Player_<Age>.pack.zs`: the player's ActorParam with its `$parent` chain
  merged (same class, AI, AS, model, equipment, components), own ActorInfo row (the player's, own id) and size
  entries (the sum of the game files each was made from), manifest `"native_copies"`. What differs (values from
  Player_Base/Player_<Age> and Bootup `Phive/Config/PhiveConfig.byml`):
  - every RigidBodySensorParam of its ControllerSet (`Player_ForArea`, `_ForArea_Horse`: LayerSensor `Player` +
    `HitToArea`, the area and loading-zone triggers; `Player_Tgt_Body`: `Player` + `PlayerTgt`, what attacks,
    pickups and contact triggers hit; `Player_Atk_AtkPlayerBody/_Punch/_Elbow`: `PlayerAttack`;
    `Player_Chemical_Body`: `ChemicalObject`) is a copy on LayerSensor `NoHit` (LayerSensorCollection[18]; its row
    and column of LayerSensorFilterTable are all 0), hit masks dropped, same shape names (the Player's code finds
    them by name, e.g. main+0x2e788d0 looks up "Player_ForArea" via main+0x837be0);
  - its contact collections (`PlayerReceipt`, `PlayerAttackReceipt`, LayerHitMask `PlayerReceipt` = 42487745) are
    copies with LayerHitMask `NoHit` (LayerHitMaskSensorCollection: 0): its own code collects no contact;
  - the entity bodies on LayerEntity `Player` that are not its ground body (`Player_ElasticBody*`,
    `Player_ReflectShield`, `Player_RideAstride`) are on `NoHit` (LayerEntityCollection[14], filter row/column 0);
    the matter bodies (it stands on the ground) and the `Object` liftable sweep stay the player's;
  - its LifeParameters lose `LifeGameDataSyncParam` (GameData 833312128 / 4225768865: the save's hearts and max
    hearts): its life is its own;
  - perception as the pack puppet's (build.py `puppet_emitter` / `add_perception`, B #187: puppet parity): the
    player's emitter (resident, SubLayerSensor `PerceptionPlayer`) without `AdvancedEmitters` (AimTerror), the
    player's AffiliationRef. Enemies see, turn to and swing at it as at the puppet; the swings pass through (Tgt on
    NoHit) and never reach the save. Stealth-guard scenes get the quiet puppet, never a real Player.
  The module makes a remote copy only as `CoopNative_<Age>` (`CoopNativePlayer::RemoteActorFor`); a pack without
  both copies turns the native player off (log line), so a plain `Player_<Age>` is never a remote copy. A local
  co-op player stays the game's own `Player_<Age>`. Tests: tools/puppet_pack/tests/test_native_copy.py,
  tests/lichii/puppet_test.cpp (names, manifest).
- **G3, the copy's body, damage and death (native_copy.py, same builder).** Values from the romfs's
  Player_<Age> pack and System/CombinationDataTableData:
  - matter bodies (all three LayerEntity `Player`): `MainMatterRigidBody` is the pack puppet's body
    (build.py `npc_matter_body`: `$parent` Npc_Default = LayerEntity Character / SubLayer NPC, Mass 60, with
    Link's own shapes and water values), so this game's Link bumps into it as into the puppet and no
    entity-layer query for `Player` finds it (item 3). `ClimbMatterRigidBody` (SubLayer ClimbingPlayer) and
    `WeightBody` (Mass 90) are copies on `NoHit`: its Player code turns them on when it climbs or stands on a
    scale or platform. The character controller (preset `Player`, its ragdoll) stays the player's;
  - its DamageParameters take nothing: every DamageRates value 0, every internal amount 0 (burn, electric, fall
    min and per metre, frozen, lava, poison bog, scorching, underwater), IsForbidInstaKill; heights, angles,
    hashes stay. Nothing in this game nor its own falls takes its hearts (the puppet has none);
  - its DeathParam names its own table `System/CombinationDataTableData/CoopNative_Player_game__death__
    DeathReasonProcedures.pp__CombinationDataTableData.bgyml` (a loose romfs file, as the game's own tables;
    size entry from the player's): the player's 14 rows with every reason ignored and no `DeathProcedure`. The
    player's table runs procedure 1645062411 (no other actor's table uses it: the player's own death) on
    LifeDepleted, SideCrushed and UpperCrushed; the copy never dies on its own, as the puppet.
  Not covered yet: the copy's weapons, bombs, arrows and other actors it makes (their own sensors, e.g. the
  sword's attack); a void-out (FallIntoAbyss is ignored by the player's table already: the Player's own code
  handles it).
- **G4, a copy never starts an event (row 353): built (module only, wrap 3 of patch 0005).** rc8 (Kakariko, both
  Links in one scene): the parked copy (500 m under, gravity 0) ran the Player's own fall-out code and asked for the
  game's void-out scene `DmF_SY_FallDown` (its EventMember's request state 1, then 3) in the viewer's game. That
  scene holds the viewer's Link in its wake-up pose; the other game saw that player "in their cutscene", parked its
  own copy, which asked for the same there: both games looped every ~4 s. A shown copy would ask the same way for
  talks, signs, chests and doors with its player's input. Every event request goes through the manager's request
  main+0xd7a820 (`HOS_COOP_WRAP_EVENT_REQUEST`), and every asker links its own actor as the starter with
  main+0x2bc440 at arg +0x1950 (the component asker main+0xfe40f0 also at +0x1968); a link keeps the actor's unit
  `[actor+0x1b0]` at +8 and its id `[actor+0x18]` at +0x10. The Director lists each remote copy's unit and id with
  its table (`CoopNativeGuard::SetStarter`), and the wrap answers "not taken" (x0 0, as the boss-death refusal) to
  a request a listed copy starts (`RequestStarter`), logged `coop: native player: Pn's copy asked for the event
  <name>: refused`. Events of our game that merely include a copy (none seen) are not refused; NPCs find "the
  player" through the player lookup (item 1), which never gives a copy. Tests: tests/lichii/native_guard_test.cpp.
- **Rejected:** a wrap of the handle-to-actor call main+0x37b420 (118 callers, many legitimate uses
  of the copy) and nulling the copy's +0x358 around a query (the copy's own code may run at the
  same time on another thread).
- **Proof:** only the owner's game test (switch ON by hand): a copy standing on a floor switch, in
  a loading zone, on a rupee, and next to an enemy must do nothing in the viewer's game.

## The switch

| Variable | Effect |
|---|---|
| (not set) or `LICHII_COOP_NATIVE_PLAYER=1` (the kit's line) | a Link with the game's own look is the real Player, on Hookshot only (the emulator has no input wraps); a pack without the CoopNative copies keeps it off |
| `0` / `off` | every copy is the usual puppet (as 0.12.0) |

Updating from an older kit: Update.bat adds the kit's `LICHII_COOP_NATIVE_PLAYER=1` line; a player's own
`LICHII_COOP_NATIVE_PLAYER=0`/`off` line written before the `options_migrated = 0121` marker becomes `=1` once
(as `pvp = off`), so turning it off again afterwards stays off.

`LICHII_COOP_COPY_CTX_REFUSE` (on unless `0`; the kit's line `=1`, design-native-copies-default-0144 P2): a copy's
update is a copy context on both runtimes (v3 patches 0089 / 0096 / 0098, patches-v4 0077-0079): its save writes are
refused (the setter given hash 0), its rumble, camera shake and HUD notice requests are skipped with each function's
own "nothing" answer, and its selected item read answers their item. `0` only logs (`coop: copy ctx:` lines), as
before 0.15.0.

`LICHII_COOP_PUPPET_ACTOR` still overrides the actor name.

## Looks on the real Player (native-look-0121)

Owner (11-29): the real Player must show every look the puppet shows: slot colour, every colour and tunic pick,
Snail's options (two-colour tunics, hair colour), gear. Read from the game's code (dump/main.plain, build e0f3ccfa);
not yet run.

**Where a puppet's look is.** Every colour co-op gives a puppet is in the textures its pack model names: the tunic
copy's tile, dark tile and other tunic textures (`CoopPuppet_<Age>_<Colour>`, `tools/puppet_pack/tunic.py`
`model_for`: the game's model with other texture names, same length, so the same layout), the vest and leather
(look-link-cs, Snail's two-colour tunic on Link), the hair copy (`Coop_<L>_Child_Hairs_Alb`), the gear copies
(`C<k>_*`, `_Look<k>` items). The puppets' wardrobes paint those copies in each player's exact colours (texture
overrides, found by the copies' marked texels). Eyes, Character Select hair on a character and the Master Sword grip
(row 277) are shader parameters (`CoopCharColours`, `CoopGearParams`). A real Player's model is `Player_<Age>`, which
names YOUR textures (the `S` letter copies, `merge_tables.py` row 202), so drawn as it is it wears your look.

**The binding is per model instance.** A model unit's material object (unit +0x108 / +0x110) keeps its own lists of
bound textures. The engine's routine main+0x34A5910 (`kSetTexture`, also the one Character Select's palette uses)
stores `{texture, descriptor slot}` at `[object + 0x50][place]` and `[object + 0x58][place]` and tail-calls the
object's update hook `[object + 0x78]` when the texture changed. The routine right after it, main+0x34A5970, sets
every place back from the material's resource (`[object]`: texture count +0xa3, list +0x18, slot
`[[texture + 0x40] + 0x90]`). So the resource is shared and the object is the instance's: one Player can draw another
model's textures while your Link and every other actor keep theirs.

**How the real Player wears it** (`lichii/hook/coop_native_look.{h,cpp}`, `CoopNativeLook::Copy`): the player's puppet
is the donor (kept made, parked out of sight). Each frame, for unit u, material m, drawn place p (< the material's
samplers, +0xa2), the real Player's place that differs from the donor's gets the donor's texture through
`kSetTexture`; a place already the same costs only reads, and one the game binds again (a tunic change) is put back
the next frame. Character Select's palette entries past the samplers are never drawn and are left alone. Gear: each
piece worn in an equipment handle (`CoopCharColours::Worn`, the same walk as Equipment Hidden) takes the donor piece's
textures in the same handle.

**What stops it** (the caller shows the puppet for that player, logged once with `Result::why`):
- `body_mismatch`: another unit, material or sampler count (for example a kit whose `Player_<Age>` is Snail's model
  against the pack's copies of the game's model, if their layouts differ: unknown until the owner's log).
- `gear_mismatch`: a piece in a handle on one side only, or another item there. The game makes the real Player
  wearing YOUR save's sword, shield, tunic, boots and gauntlets (its EquipmentUser reads `PlayerStatus.Equip*` once,
  as a puppet's does). Since looks G3 the Director equips another player's real Player with their gear
  (`Director::Equip`, the same call `0x2df7b20` and rules as its donor; never a local co-op player's), so the two
  wear the same pieces. Left as a mismatch: a sword or shield they no longer wear (no game call takes it off, and a
  real Player made again would wear your save's gear again, so it is never made again for a piece), and a piece
  left off puppets (issue 232). What the equip call writes (dump, `f_7102df7b20` and the 236 functions it calls
  directly): only the slot's own block on the module side; in the game, one GameData write, for boots (kind 9,
  `f_7101013f20`: the saved Bool `0x68a50809`, member `0x8fc90019` of the `PlayerStatus` struct, set to 1 when it is
  0, whoever wears the boots; its only reader, the armor take-off's `f_71002147a0`, then switches the belt materials
  `Mt_Belt_C` / `Mt_Belt_A`). Every puppet and donor wearing boots made that write from 0.11 on. Now, for every co-op copy
  (puppet, donor, real Player: all through `Director::Equip`), the game's get there (`f_7100179f70`, the entry's live
  byte +0x16 only) reads 1 while the call runs: the call carries that byte as `Call::hold_one`, and the runtime's
  `CoopCallers::Invoke` (Hookshot's RunCalls, directly around `g_api->call`) writes 1 when it is not 1 and writes
  back the value it read when the call returns, fails or throws; a call not made never sets it. The set (`f_7100608a10`, a push into the Bool queue) is then never made; the
  saved copy, the save-file mask and the queue are never touched, and their boots are worn whatever our flag is. The other gear
  calls (`kEquipChangeState`, `kEquipState`, `kUnequipArmor`, `kShowHeadArmor`, `kHeadArmorHairBack`) and the other
  kinds reach no GameData write. `SeqSyncPlayerEquipmentAndGameData` is in no AI of the romfs.
- a character picked (another model, not textures) is that character's own real Player when the pack made it (G4,
  below), else it stays the puppet.

**G4, a Character Select character as a real Player (g4-charsel-step2; read and unit-tested, not run in a game).**
- Pack (`tools/puppet_pack/native_copy.py`, only with the mod): per character file and age it has a model for,
  `CoopNative_<Age>_C<nnn>` = the native copy with its puppet's pieces: ModelInfo project `Player_<Age>_C<nnn>` (the
  mod's hook only redirects the exact project `Player_<Age>`), the mod's retargeted AnimationParams with the
  character's own clip sets, its cloth when the mod has one, ActorInfo heaps at least the mod's `actor_heaps`.
  The manifest's `native_copies` lists them after the two Link copies.
- Module: `Planner::ActorFor` gives a picked character `CoopNativePlayer::NativeCharacterFor(age, file)` when the pack
  lists it and it did not fail here; the donor is the character's puppet `CoopPuppet_<Age>_C<nnn>` (same model); the
  look key has the character. Otherwise the character's puppet, as before. Link's real Player never wears a mesh.
- A character's real Player that fails (2 create timeouts, `kRefusedTunicFallback` refusals, a failed probe, does not
  follow) drops only that copy (`Director::NativeFails`: the failed list, so that character is its puppet from then on);
  every other real Player stays. Link's real Player failing ends them all as before.
- With PvP (on by default since 024be2c80; g4-charsel-step2-r): a `--puppet-pvp` pack also makes each character
  copy's PvP twin `CoopNative_<Age>_C<nnn>_Pvp` (the character copy plus what `CoopNative_<Age>_Pvp` adds: Tgt sensor
  and collection, damage rates, LockOn/AutoAim sender, AttackParam rows), listed right after it. A PvP player's
  character is that twin (`Planner::ActorFor(..., pvp)` checks the twin is listed and did not fail; Plan's twins add
  the suffix) and its donor the character puppet's `_Pvp` copy; a pack without the twin, or a twin that failed, shows
  the character's puppet `_Pvp` copy.
- Not proven: the player's own code on a 497-685-bone character skeleton as a second Player; whether the mod's heaps
  are enough for it.

**Wired (native-look-0121 2/n; the row 11 switch decides whether any of it runs).**
- Planner: a real Player's target names its donor (`Target::donor`: the actor the plain copy would be, with their
  tunic copy and colour) and the player's `Planner::LookKey` (age, colour, tunic copy, look copy, gear).
  `NativeShows` no longer refuses a colour, tunic copy or look copy; a character still stays the puppet.
- Director: each donor is a target of its own, number `kDonorBase` (0x40) + n, `Show::hide`: made, parked under the
  floor and deleted by the same code as a hidden puppet, so no tag, Navi, map icon, sound, lift or PvP goes with it
  (all of those go by a player number below 32 or a shown copy). It wears its player's gear while parked (only a
  donor: `Equip` still skips hidden puppets), so the real Player can take the gear textures. `NativeLooks()` lists
  each live real Player with its live donor and its block's `kNativeLook` cell.
- Hookshot (`coop_hookshot.cpp` `CopyNativeLooks`, each frame before the wardrobe): `CoopNativeLook::Dresser` runs
  `Copy` for each (64 calls each, 192 a frame), says once when a player wears their look, and refuses a player
  (`CoopPuppet::NativeLookFailed`) after a mismatch seen for 3 s without a break or no donor/model in 15 s. A refused
  player is the plain copy until their LookKey changes; the other players' real Players go on (not `NativeFailed`,
  which ends them all). Eyes, hair parameters and the grip: the real Player is already one of the wardrobe's and
  the gear parameters' targets (`DressTargets` lists every live slot).
- Room for the donor in the game's effect heap (`lichii/hook/coop_elink_heap.h`, `Director::ELinkRoomWait`): a body is
  never made into a heap without room for it. The body that shows a player needs one room, a hidden one two. A donor
  that stands in for a real Player without its look is the body shown (`LastRoom`), so it needs one, unless another
  player's own body still has to appear. While the donor waits for room the 15 s above do not run
  (`LookView::room_wait`); the slot looks again once a second. A shown body that waits (the player's own, or the donor
  that stands in for it) gets the room of the donor of a player who is not shown here; that player's real Player goes
  with it (`Director::LookRoomStep`).
- A player's own body is made before their donor, after a scene load too: the donor goes first only when the own body
  has been missing for 30 s (`Slot::missing_since_ms`) and does not itself wait for room.
- A refusal for a wait is tried again in the same scene when there is room, after 5 s, then 10 s, up to 4 minutes
  (`LookRetry`; from the start on our next scene load). Not while the player is carried or our cutscene runs,
  nor while the PC is nearly out of memory or in a scene where the game dropped a create for want of memory. Before,
  one refused donor left the player the plain copy until the next scene load, and bosses pick real Players only.
- Until the first copy (a frame or a few after the real Player is made) it shows your look.

**Animations (native-look-0121 3/n).** The real Player is given only the move stick (above), so it shows by itself
only what the stick makes: standing and moving. `Planner::NativeMoves` takes the sender's AS command (PLAYER_SAMPLE
field 7): one of the Player's own stand-and-move commands (`Planner::kNativeMoveCommands`, read from the AS command
table of romfs `AS/Player_Child.root.asb` / `Player_Adult.root.asb`: "Wait", "WaitAgainst", "WaitUnbalanced",
"WaitUnsteady", "Move" (walk, run and dash in one blend), "Turn", "Brake", "MoveIceEd"; and the emulator-era "Walk" /
"Run") or none yet = the real Player; any other command = their puppet, which shows it as in 0.12.0 (AS command played, gear and items in hand,
Ocarina notes, sounds). That covers sword swings, rolls, jumps, items and the Ocarina, Z-targeting and the shield,
the crawl when downed, emotes, idle animations (row 324), carrying and lifting, swimming, climbing; riding and PvP
were already the puppet (`NativeShows`). A pose copied onto the real Player's own AS was not taken: the game's Player
code picks its animation every frame from its own state, so a played command would be replaced on the next frame
(not proven either way without a game run), and a button given to it would act in the viewer's world.
- Row 376 (owner, rc17: "when they move their animation doesn't show so it looks like they're walking really
  fast"): the Player's own AS (romfs `AS/Player_Child.root.asb`, `Player_Adult.root.asb`) has no "Walk" or "Run"
  command; walking, running and the dash are "Move", so a moving player was always shown by their look donor (rc17
  native-pvp-0130: "Move", "Turn", "Brake" and "MoveIceEd" are now the real Player's; MoveStart / MoveEd / MoveDash
  are node names in the AS's string pool, not commands). The donor (slot number `kDonorBase` + n) takes player n's full-body pose copy
  while drawn (`PoseNumberOf`, `Director::PoseFrame`), as their plain puppet does: the pose tracks are kept per
  player number, and looked up by the donor's own number it found none and played the bare "Move" command, a blend
  on the Player's own speed variables that a puppet with no input leaves at 0 (it slid with no walk cycle).
- Riding (rca-epona-seat-rider-floats-0144, `LICHII_COOP_HORSE_SEAT=1` only, default off): a real Player the game's
  ride seats on their horse copy (`Director::HorseRideCall`) is the one exception to "only the move stick": the bare
  ride call seats its Rider, but its Player stays in the on-foot Wait (main verb 40), so it stood on the seat point.
  While it is mounted, `Director::HorsePoseCall` plays its player's sampled horse command (`CoopDbno::Body::Riding`:
  `Horse*`, `AimHorse*`, `Rideon*`, `RideOn*`, `DismountHorse`) on its AS slot 0 with Animate's own steps
  (`Director::PlayFollow`: the game's play call main+0x2022a0, then the frame). A sample that is no riding name keeps
  the last one. Its own Wait played over it is played again the next frame (line `horse seat: P<n>'s copy plays its
  own '<A>': '<B>' played again (n so far)`, once per 60). It is drawn only once its own slot 0 has played a riding
  command (`Director::HorseSeatFrame`); until then their donor stays drawn at the same place. One line every 60 frames
  for the whole ride: `horse seat: P<n>'s copy at the seat: copy (x,y,z), their sample (x,y,z), apart D m, horse
  copy (x,y,z), own AS 'A', theirs 'B', main verb V, rider state S`. No place or turn of ours while mounted (the game's
  attach carries it). Not run in a game yet.
- Riding probe (build-epona-seat-ride-verb-b0-0144, design-epona-seat-ride-verb-0144 B0, same switch; reads only,
  `coop_ride_probe.h`): the rider's own game logs `coop: ride: probe ours: main verb V, link 6d8 id X, link 710 id Y,
  flag b0 Z, rider state S, horse D m` while an Animal_Epona_Adult is within 6 m or it rides, on any change, else every
  60 frames. The watcher's seat line and its ride-call line gain `link 6d8 id X, link 710 id Y, flag b0 Z`, and its
  copy's ground-first wait says `horse seat: P<n>'s copy waits beside their horse copy: ...` every 30 frames. Links
  are Player work +0x6d8 / +0x710 (id at +0x10, -1 empty), the flag work +0xe58 bit 0. For Q1 + Q2 only.
- To the puppet at once (the action is never missed); back to the real Player once they have moved for
  `kNativeBackMs` (0.5 s) without another action.
- Show/hide only, never a delete or a create (review-c123-27 on df80c980e: deleting the real Player on each action
  and making it again churned actors and showed each new one in the default look until the Dresser had dressed it).
  The Planner keeps the target's actor the real Player and sets `Target::native_parked`; the Director then parks the
  real Player 500 m ABOVE their place (`kNativeParkLift`, row 353: under it, at `kHideDrop` as a puppet, its own fall-out code asked for the void-out scene; by the game's setter) with its character controller's gravity scale
  0 (`Director::NativeGravity`: the game's own OneShotPhysicsCctSetGravityScale call, main+0x29015a0, cct
  vtable+0x1f0; 1.0 back on show, the value the game's own resets give, e.g. main+0x27d443c), so it does not fall;
  re-posed only if it still moves off that spot (logged once a park), and a
  still pad (`CoopPlayerInput::Wraps::SetParked`: no input, their frames meanwhile dropped) and draws the donor as
  their puppet (its target a copy of the player's: animation, gear, sounds; counted as player n's shown copy in
  `LiveMask`/`LiveSeenActor`). Back: the donor is parked again and the real Player put on their place, the same frame.
- Row 381 (owner, rc17s: "Link puppet sometimes does a roll walking down stairs", "puppets roll randomly"): the real
  Player is run by the game, so it also plays commands of its own. Parked 500 m up with gravity 0 it is in the game's
  fall; it came back only while its player moved (`kNativeBackMs`), so it landed with the stick held: the game's
  landing roll, which their player never did. Now it **settles** first (`Slot::native_settling`, set at every park):
  back on their place, input and gravity live, but not drawn while their donor stands in (`Director::NativeShown`),
  until its own AS command (slot 0, read by `Director::OwnCommand` through the chain `PlayerReader::read_animation`
  reads our Link by) has been one of `Planner::kNativeMoveCommands` for `kNativeSettleFrames` (4) frames in a row
  (`Director::NativeSettle`). The same while shown: a fall, landing or roll of its own (a stair step, a ledge) hands
  it to their donor from the next frame, and back once it stands or moves again; the swap follows the donor's choice
  at the frame's start, so there is no frame with both or neither drawn. Each own command that does this is logged
  once a copy: `Pn real Player plays '<command>' by itself`. Not read (no AS chain): drawn on the frame after it is
  back, as before. Related: row 382 (a parked twin keeps game state of its own: the lock-on target).
- The real Player is shown only once it wears their look (`Director::NativeReady`: live and
  `CoopNativeLook::Dresser::Dressed`, passed by `CoopPuppet::NativeDressed`); until then the donor stands in.
- Each park/show is logged: `Pn real Player parked (<why>)` / `Pn real Player shown`. A command the real Player
  could show by itself (a jump off a ledge, a landing) joins the list once its name is seen there.
