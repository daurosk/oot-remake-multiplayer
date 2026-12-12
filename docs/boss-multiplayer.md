# Bosses built for more than one player (design notes, 2026-11-21)

The question asked of every boss stage: **is it fun with two to four players, and if not, how should it change so
the fight feels built around a group** (the way Four Swords builds its fights around several Links)? This page is
the plan; [dungeons-boss.md](dungeons-boss.md) says how the sync works today.

## What every fight has today

- One game runs the boss (its owner); the others show a copy that follows it (native boss sync). Hits from every
  player count, the death plays once in each game, the heart container is one per player.
  The copy's own AI asks (brain and action verbs), its own minions and its own shots are skipped through the game's
  wraps, which wait for the boss table while another thread holds it (2026-11-23, probe 3 f-19): they used to let
  the game run its own then, about once a second, so Twinrova's copy dropped the owner's fire attack for its own
  Fly_Start and started it over from PreAttack again and again, never reaching the shot.
  A boss body that is dead in a game (its life 0 there, or its owner's death) runs its own changes on that game's copy
  from then on, as a plain enemy does, whether or not the fight's outro has begun: Koume and Kotake's own death flow
  starts the fusion event (run 20261123-092928: with every copy change skipped neither game fused), a Bongo Bongo
  hand falls and grows back on its own (then takes the owner's verbs again and its Life is held again), a mini-boss
  or Barinade jellyfish dies as in its owner's game.
- **Boss turns** (#308 and `boss-turns-0119`): the boss goes to the next player by number at the end of **every**
  attack in its owner's game (4 s at least with one player, `boss_turn_us`, so a quick combo is not split), so its
  AI fights each player in turn. A player who is down, dead or paused is skipped, and is in the round again at the
  next attack's end once up (their puppet is seen by enemies again then too).
- **Turn length per boss** (design-boss-part-targets S2/S3, `server/boss_turns.hpp` `turn_rule`): a turn waits for
  the boss's row: Queen Gohma and Ganon (both halves) 2 attack ends and 6 s with one player (she reaches the player
  she crawls at; his tail gets time behind him), Twinrova (the sisters' manager and the fused Twinrova, her own root
  in stage 2) 4 attack ends and 12 s (the Mirror Shield charges on three shots of one player); every other boss the
  rule above. Counted again from each change of owner. Bongo Bongo: an attack end of either hand (his hands' phase
  has no attack on the body) turns his whole group, never while a hand attacks or was hit lately. Log: the turn
  line adds ` (attack N of M)` for a row of more than one, and says `a part's attack ended` for a hand's. The way
  back: `SessionConfig::boss_turn_table = false` (every boss on the default row). Tests: `boss_parts_test.cpp`
  (rows), `session_test.cpp` (`bpt S2`, `bpt S3`). The rows are reasoned, not measured.
- **Never stuck on a player who cannot fight** (2026-11-21, every enemy): a boss, or any enemy in its fight, leaves
  an owner who goes down or dies at once and one paused after 2 s (`fight_owner_dead_us`, `fight_owner_paused_us`;
  out of a fight the old 10 s and 6 s), for a player up and playing. With nobody up it stays where it is.
- **Never mid-roll from an owner whose game still runs the roll** (row 361, meeshmouse, 3 players: King Dodongo rolled on in the lava pit for good and all three had to reload). His roll (`Rolling_Start` to `Rolling_End_Turn`, `coop::protocol::anim::IsRoll`) goes straight to a place his own game's AI set at its start and ends only where his body hits a wall (`DungeonBossDodongo.action.spinattack.module.ainb`: `OneShotTargetSetFromPosAndRot`, `QueryPhysicsCctCheckWallHit`). The roll downs Links, and a downed (or dead) owner gave him up at once: the new owner's AI chose again mid-roll from where he was (row 325's re-choice; it does not have the old owner's target) and its roll toward its own Link could cross the pit, where no wall ends a roll; nothing gets him out of there. With three players a roll downs an owner far more often than with two. Now a boss whose owner's samples show a roll stays with an owner that is downed or dead, whose game still rolls him to his wall, until the roll ends (the next move is a hand-over between moves, as a turn's), at most `boss_roll_hold_max_us` (15 s; 0 off) from the roll's start. An owner that is loading (its boss is gone), paused (its boss stands still), held in a cutscene of its own (its boss stands in the event: `owner_in_own_cutscene` needs his samples unchanged for 3 s, so a hold would freeze him on every screen) or gone hands him over at once. Log, once a roll: `boss roll: <actor> of player N rolls on in its owner's game (<why>): no hand-over until the roll ends (row 361)`; stat `boss_kept_mid_roll`. Tests: `session_test.cpp` (row 361, 2 and 3 players). A game made his owner mid-roll (that hand-over, or a hold's end at 15 s) no longer chooses again: his roll goes on to the place the old owner's was heading for, carried with his move state ([dungeons-boss.md](dungeons-boss.md), row 361).
- **Nor on a player held in a cutscene of their own** (row 164 follow-up): an item get, Navi's talk or a late intro of their own game holds the owner's Link, and the boss's AI (which fights that Link alone) stood with it on every screen. A boss whose owner has been `in_cutscene` for 3 s (`fight_owner_cutscene_us`; 0 off) goes to a player up, playing and in no cutscene. Never while the boss itself plays an event or its death or is at life 0 (its own intro, phase change or death: every game is in that one, the owner's AI is in it on purpose), and never to a game in a cutscene too. Only a boss whose AI stands in that event: never in its attack (`attack_hold_max_us`), never while a piece of it holds its owner's Link (row 232), and only once its owner's samples show one move (animation, action verb, life) unchanged for those 3 s, so a boss that grabs or throws its owner's Link (Morpha's tentacle: an event of about 6 s in its owner's game) keeps it. Stat `boss_from_cutscene`. Tests: `session_test.cpp` (row 164 follow-up).
- **Plain enemies take turns too, for the big melee kinds only** (`enemy_turns`, on; the kinds are the hook's list
  `TurnsAsEnemy`: Moblin, Lizalfos, Dinolfos, Stalfos, Like Like, Iron Knuckle, each with its variants; the hook sets
  `object_presence::takes_turns` for them, so a kind not listed never turns, and an older build never does). The
  rule is a boss's, with caps: only at the end of the owner's own attack (never mid-attack), at most one move per
  enemy per 15 s (`enemy_turn_gap_us`), and only while the owner and the next player are both up (not downed,
  loading or paused) and within 12 m of it (`enemy_turn_m`). Why the caps: a plain enemy's AI chases only its owner's
  Link, so a turn walks it over to the other player and back (the shuttle of report 138, docs/objects.md "Sticky
  target"); at 15 s a swing from one player to the next is a change of target, not a shuttle. Balance: a turn goes
  only to a near player who owns fewer fighting enemies than the owner does, the one with the fewest (ties by player
  number after the owner), so a player holding two Moblins hands the next free turn to the one with none, and two
  players with one each keep theirs. A pack (Lizalfos, Dinolfos, Stalfos) moves with its root, so only the root
  turns. Solo, or with one fit player near: nothing changes. No setting (the switch is `enemy_turns` in the server
  config), no message change. The server's `enemies:` line counts them as `enemy turns`. Tests: `session_test.cpp`
  (`ai-turns:` cases, among them 3 players round with no back and forth), `objects_test.cpp` (`TurnsAsEnemy`).
- **A stun hands the boss to the stunner, also right after a turn:** a stun in another player's game (Gohma's eye,
  a ball sent back into a copy Phantom Ganon or Ganondorf) asks the boss over at most every 8 s
  (`boss_hitter_cooldown_us`), counted from the last change that was no turn (`Object::hitter_changed_at`): with a
  turn at every attack, a count from every change refused nearly every stun.
- The difficulty scales by the number of players (2 players: boss life 160%, damage 105%), fixed at the boss's first hit
  for the players then in the boss room ([protocol.md](protocol.md), `BOSS_DIFFICULTY`). The server knows who is in
  the room from each game's `BOSS_ROOM`. A load straight into the room (a warp, a teleport, a move in from another
  scene) sends it before the first sample of the new scene; the server keeps that room through the scene change
  (issue 402: two players in Gohma's room counted as 1). Test: `tests/server/session_test.cpp`, "a boss room said
  before the scene's first sample is kept". Not yet proven in game.
- **A life refill (a phase change) is everyone's at once** (fix-boss-refill-hits, #150 tail): the owner's game alone
  judges the boss's life; every other game holds its copy at life 1 or more and sends its hits to the owner. When the
  owner's boss refills, each copy that has less takes the refilled life through its own Life step (never a write).
  A hit that lands on a copy before it has (its own Life step cuts it at the old life: held at 1, or a stop of its
  stale state) goes whole to the owner, at once when held at 1, else after the step's 300 ms wait; before, only the
  fall the copy showed went, so the guest's first hits after a refill were lost. A copy level with its owner keeps
  its own game's cut as before. The server raises the base of its hand-over cap with the life
  (`session.cpp`, the hit window), so a hand-over right after a refill no longer gives the new owner the life from
  before it. Log: `boss: life raise <actor> old=N new=N by=P` (server) and `boss: hit on a copy below its owner's
  life counted whole` (client); `boss: hit dropped <name> life=N shared=N` should never show. Tests:
  `objects_test.cpp` and `session_test.cpp` ("refill").

What that does not give yet: **an attack aimed at more than one player at once**. The game's AI picks one target,
and a shot or a grab is real only in the owner's game (a copy's own shots are refused, the owner's come as copies),
except the split shots below.

## Tools we have or can build

| Tool | What it does | State |
|---|---|---|
| Turns | the boss fights each player in turn, between attacks | in (proof runs) |
| Turn length | per boss: every attack, every second attack, every N s | in (server table `boss_turns.hpp`; not seen in a game) |
| Split shot | an attack's shot made in **every** game, aimed at that game's own Link: each player gets the ball / the rock / the beam at the same moment | in for every name in `kSplit` (`coop_enemy_shots.cpp`: Phantom Ganon, Twinrova, Ganondorf, Ganon, King Dodongo's fire and more; #308, `CoopEnemyShots::IsSplitShot`); see "Who each boss attack goes at" |
| Half split | a split shot in half the games, the other half the next time (every other attack) | to build on split shot |
| Part targets | a boss of several bodies (Bongo Bongo's hands, Twinrova's sisters, Morpha's tentacles) gives each body its own target player | in for Morpha's tentacles and Twinrova's sisters (own_owner parts, server `boss_parts.hpp` `pick_part_owner`; not seen in a game); Bongo Bongo's hands to build |
| Stun for all | a stun in one game stuns the boss for everyone (the stun hand-over already moves him to the stunner) | in |

## Boss by boss

### Queen Gohma (Deku Tree, child)
- **Ceiling / wander:** she crawls toward her target and drops eggs. With turns she goes after each player; the
  eggs hatch in every game. Fun: yes, one player stuns the eye with the slingshot, the others slash.
- **Change:** none needed. Later: more eggs with more players (the enemies scale says 125%).
- **No split shot (from the game's files):** Queen Gohma has no spit or other shot. Her pack's `ActorHolderParam` holds one made actor, `Enemy_DungeonBoss_Gohma_Egg` (her eggs, made by `DungeonBossGohma.action.spawn` through `OneShotActorHolderTryRequestCreateActor`, from the boss owner only, #178), and no `*_Bullet_*` actor of the game is hers. Her attacks are the claw (`action.basicattack`) and the jump off the ceiling, both on her own body.

### King Dodongo (Dodongo's Cavern, child)
- **Inhale / fire breath:** aimed at one player; any player can throw the bomb in. **Roll:** chases one player.
- Fun with turns: yes (whoever he faces is the bait, another bombs him). **Change:** turn after **every** roll and
  every breath (turn length = every attack), so nobody waits a whole minute.

### Barinade (Jabu-Jabu, child)
- **Tentacles (3), jellyfish ring, body:** the beam is aimed at one player.
- **Change:** part targets for the tentacles' zaps (each player cuts one); the jellyfish ring spins toward its
  target, so turns every attack. Not tested yet (no save with Barinade's room before his fight).

### Phantom Ganon (Forest Temple, adult)
- **Stage 1, paintings:** he rides out of a painting toward his target; the others can shoot him. With turns each
  player gets a ride at them. Fun: yes.
- **Stage 1, the leap:** he leaps out of a painting and throws a bolt at the room's middle; four shockwaves run
  out from it in a cross. As copies flown on the owner's path the shockwaves hurt nobody but the owner. **Done
  (split shot):** every game makes its own bolt and its own four shockwaves, seen and felt in that game only, so
  each player dodges one cross, the same one, at the same moment.
- **Stage 2, the ball rally:** today one player rallies with him, the others watch. **Done (split shot):** each
  player gets their own ball at the same moment, seen and played in their own game only. The owner's Ganon sends
  it back as alone; a copy's cannot (his AI runs in the owner's game), so a ball sent back into him stuns him in
  that game and the stun hand-over gives him to that player for the sword hits.
- **Stage 2, the goal (asked for, the hardest):** he does not go down until **half of the players** have sent
  their ball back into him. Each game reports its return to the server (a new message, or a DAMAGE 0 with the
  rally's round), the server counts the players of that round, and the knockdown is held in every game (the
  owner's too: its own stun reaction waits) until the count reaches half (2 of 2 or 3, 2 of 4); then everyone sees
  him fall at once and the one who made the last return owns him. Needs: a way to hold the game's own knockdown on
  the owner's Ganon (patch 0007's Life step hold is for life, not for the reaction), and a round count per rally.

### Volvagia (Fire Temple, adult)
- **Holes / head out:** the hammer player hits the head; **flight + fire breath:** at one player; **falling rocks:**
  around one player.
- **Change:** split shot for the falling rocks (rocks around every player); turns every flight.

### Morpha (Water Temple, adult)
- **Tentacle grabs:** one target. **Nucleus:** one player hookshots it out, another slashes it: the best
  two-player moment of the game already.
- **Change:** part targets: with more players, one tentacle per player (the game makes two late in the fight);
  turns every grab.

### Bongo Bongo (Shadow Temple, adult)
- **Two hands, the eye:** both hands must be stunned, then the eye shot. Built for two players already: one takes
  the left hand, one the right.
- **Change:** part targets: the left hand goes for one player, the right for another (today both go for the
  owner). Turns between slams.

### Twinrova (Spirit Temple, adult)
- **Stage 1, Koume and Kotake:** fire and ice shots, three of one kind charge the Mirror Shield.
- **Part targets (0.14.1, issue #150, design-boss-part-targets phase 4; not seen in a game):** Koume and Kotake are
  own_owner parts of the battle manager, so each sister runs in, aims at and shoots from her own player's game
  (two players each duel one sister). With 3-4 players a sister moves on to the player holding none at the end of
  her attack, after 4 of her attack ends and 12 s with one player (her root's `turn_rule`, so the Mirror Shield can
  charge). A sister at life 0 or in her death never moves. The manager keeps its owner and row 222's rule below and
  still decides both sisters' battle state (S4). Log: `boss part: Enemy_KotakeKoumeBattleManager part
  Enemy_DungeonBoss_Koume -> player N (why)`.
- **Stage 2, Twinrova:** one body, one target: turns every attack. Later: a charged Mirror Shield blast from any
  player stuns her for all (stun for all).
- **Row 222 (sisters held in an attack, the fight never ends; reports/twinrova-222-2.md):** each game's
  `Enemy_KotakeKoumeBattleManager` chooses the sisters' battle state from its own Link, and only their brain and
  action verbs are synced. Option C (enemies-01110, the safety net): the manager is flagged
  `object_presence::battle_manager` and the server moves its group only from an unfit owner (paused, dead,
  loading, gone) or an unready one, never by distance, a nearer player, a chase or a stun hit, so a new owner's
  manager no longer takes over mid-fight on a state it never knew. Option A (one manager decides for every game,
  its orders carried through the game's own message path) is its own branch, twinrova-a-01110.

### Ganondorf (Ganon's Tower)
- **Energy ball rally, multi-ball, light arrows:** the same as Phantom Ganon's stage 2 (asked for): his ball at
  every player at once (split shot; `DungeonBossGanondrof_Bullet_` is on the list, his own `Ganondorf_Bullet_*`
  names to be read in a run), and he goes down only when half of the players have sent theirs back into him; a
  light arrow from any player stuns him for all.
- **Row 211 (a ball sent back by a player who does not own him):** the ball is a split shot, so the hitter's own
  ball goes back natively in the hitter's game, into that game's copy Ganondorf. Its hit there is his own
  weak-point interrupt (interruptweakpointhit, `DownTimeAtLightBallHit` / `DownTimeChargeLightBallHitArray`), and
  it plays `LightBallDamage_Start/Loop/End`. The objects walk did not read that name as a stun
  (`CoopObjects::IsStunAnimation`), so the copy's own stun was never told to the owner. Nobody got him handed over,
  the owner's poses ran over the stun, and the return did nothing. Now the name is a stun, like the others with
  another first word (Ganon's light-arrow downs, `StunA`.. of the Lizalfos and Gerudo Thief, Big Octo's
  `ShortStun`). Phantom Ganon's ball knockdown is `Down_Fall*` / `DownTimeReaction*`, which was read already.
  Open: his volley (`Parry`, an action of his own AI) runs only in the owner's game, so in a copy game the first
  ball sent back stuns him.
- Not tested yet: the boss rush stage did not place him after a `warp` (no boot event; see "Boss rush stages reached by
  a warp" below). The route now asks `DreamBossStage_Rematch_Ganondorf_Start` after the warp.

### Ganon (final battle)
- **Stage 1:** he faces one player; the tail is the weak spot. With turns the player he faces is the bait and the
  others go for the tail: the most Four-Swords fight in the game as it is.
- **Stage 2 (sword lost):** same; turns every swing.

## Who each boss attack goes at (read-150-boss-aim-0141, issue #150, code read of dev 60c7d44af; sisters row after build-bpt-4, 6b9ec6c9f)

Static reading of dev, no game run. "Owner" = the game that runs the boss (or the part). Two rules pick the target
for every row unless the row says otherwise:
- **Our turn rule** (`server/session.cpp` `Session::next_turn`, rows in `server/boss_turns.hpp`): at the end of an
  attack (Gohma and Ganon: 2 ends and 6 s; Twinrova: 4 ends and 12 s; Bongo Bongo: either hand's end turns his group)
  the boss goes to the next player by number who is in the boss's area, has played the intro, is up and playing.
  The host is only player 1 in that order: the code has no host or guest case. A late joiner is in the round from
  the attack end after their own intro played; a hand-over (turn, stun, owner down or paused) gives the boss to the
  new owner's game, whose own AI chooses again.
- **The game's own perception** in the owner's game (dungeons-boss.md "Every player is a target"): the boss sees the
  owner's Link and every puppet of a player who can be fought; first seen, kept while seen, the last attacker drawn.
  So the owner's AI may aim at a puppet; that player's own game then shows the attack at them.

| Boss | Attack | Who picks the target | Proof | 2 players: what each screen shows | Left open |
|---|---|---|---|---|---|
| Queen Gohma | crawl, claw, ceiling drop | turn rule (2 ends, 6 s) + perception | boss_turns.hpp:36-38; dungeons-boss.md:268 | she goes at the turn's player on both screens | - |
| King Dodongo | fire breath | turn rule + perception; every game makes its own fire (split), aimed at the owner's Target slot 1 place | coop_enemy_shots.cpp:66-71; coop_brain_state.h kAimSlots (fix-boss-sync-sh2-aim) | the same sweep on both screens, at the player the owner's AI faces | the SH2 "aim slot 1" log line was never read from a run |
| King Dodongo | inhale, roll | turn rule + perception; a roll keeps its owner to its wall | "Never mid-roll" above; session.cpp row 361 | the roll goes where the owner's AI set it at its start | - |
| Barinade | beam | each game's own beam (a lasting beam, never shared), aimed at a place, never an actor id: the verb's TargetPos, which the asking node copies from the actor in Target slot 0. A copy's own fight AI asks the move on every frame with its own slot 0 (its own brain's pick), and its game runs that ask; the owner's place (where the owner's target stood) goes in only at the move's start, or while the copy's own AI has not asked the move for 30 frames | AINB: `Enemy_DungeonBoss_Barinade_LandBattle_*Form.actionseq.root` [0] `ExecuteBSAInvokeActionVerbWithArgs` (verb 112, TargetSlot 0, TargetPos and AttackPos from [1] `QueryTargetGetTargetInfoActor`); `Enemy_DungeonBoss_Barinade.action.BasicAttack` [2] `QueryBSAGetActionVerbArgs` TargetPos -> [1] key TargetPos, every frame; coop_boss_native.cpp:1039-1074, 2239-2248; protocol.md component 20 (places only) | each screen's beam goes at the player its own game picked: its own Link or a puppet, so the two screens may point at different players | read-150-barinade-beam: not seen in a game; no stale id and no empty aim |
| Barinade | tentacles, jellyfish ring | turn rule + perception (plain parts of his group) | coop_objects_sync.cpp:425-428 | the ring spins at the turn's player | - |
| Phantom Ganon | painting charge | turn rule + perception; the painting's own tree runs per game from its game's messages | coop_objects_sync.cpp:431-435; bsc-leftover-read (PG painting P1) | the rider comes at the owner's target on both screens | - |
| Phantom Ganon | leap bolt + 4 shockwaves | no target: the room's middle; split, every game its own | coop_enemy_shots.cpp:50-53, 66 | each player dodges the same cross in their own game | - |
| Phantom Ganon | light balls (stage 2) | split: every game's copy fires its own ball, at that game's own Link | coop_enemy_shots.cpp:53-56, 66; "Split shot" above | each player rallies their own ball at the same moment | **not seen in a game** (the #150 report: "light orbs go at player 1" was before 0.11.9) |
| Volvagia | flight + fire breath | turn rule + perception; the breath is a lasting beam that follows the body | coop_enemy_shots.cpp:15-19 | the breath points where the owner's body points | - |
| Volvagia | falling rocks | each game's arena, at its own Link | "Volvagia's falling rocks" below (row 234) | rocks fall on every player | whether a copy's Volvagia switches its arena on: not checked in a game |
| Morpha | tentacle grab | each tentacle has its own player (own_owner); its search and grab run in that game | coop_objects_sync.cpp:438-444 | each player can be grabbed by their own tentacle | - |
| Bongo Bongo | slam, clap, punch (both hands) | both hands follow the body's owner; the turn rule turns the group at either hand's end | coop_objects_sync.cpp:444-446; boss_turns.hpp:42-44 | both hands go at players picked in one game | own hands per player: design-boss-part-targets phase 6 (to build); clap aim not known (read-bpt-5) |
| Twinrova (sisters) | fire and ice beams | each sister has her own player (own_owner, server `pick_part_owner`) and aims in that player's game; every game makes the bullet (split) at the owner's prepared place (shooter table) | coop_objects_sync.cpp:451-462; coop_boss_shooter_table.h:12-16, 37 | each sister goes at her own player on both screens | not seen in a game |
| Twinrova (fused) | fire, ice, mixed shots | turn rule (4 ends, 12 s) + perception; split, at the owner's place | boss_turns.hpp:33-34; coop_boss_shots.cpp:37 | she shoots at the turn's player on both screens | - |
| Ganondorf | energy balls, multi-ball | split: every game's copy fires its own, at its own Link | coop_enemy_shots.cpp:46, 66-68 | each player rallies their own | **not seen in a game**; his volley (Parry) on a copy: NoteOwnRally, not seen |
| Ganondorf | dash, slam, shockwaves | turn rule + perception; shocks split | coop_enemy_shots.cpp:58-61 | at the turn's player | - |
| Ganon | sword swings, tail | turn rule (2 ends, 6 s) + perception | boss_turns.hpp:39-41 | he faces the turn's player | - |
| Dead Hand | grab (hands), bite | the hands are plain enemies (the nearer player owns each); his body: turn rule + perception | "Mini-bosses" below (row 232) | a hand grabs the player near it | - |
| Dark Link | every move | **owner's Link only**: his Player* keys read his own game's Link and are never carried | "Mini-bosses" below (Dark Link row) | he answers the owner's moves on both screens; with turns, each player's in turn | proposed fix-150-darklink-aim |
| Big Octo | facing, spin, Shabom | turn rule + perception; Shaboms are owner-made minions | coop_objects_sync.cpp:465-466; "Mini-bosses" below | he turns to the turn's player | - |

No row keeps "always player 1". What is left of #150: attacks aimed at one player while others wait (Bongo Bongo's
hands) and Dark Link's mirroring of the owner. Barinade's beam is each game's own aim (row above).

## Findings of the every-stage runs (2026-11-21, two games, the boss rush stages)

- **Synced and dying once for both, with turns at attack ends:** Phantom Ganon (stage 1; stage 2 needs real arrow hits
  in the paintings, a test hit only takes life), Volvagia, Morpha, Bongo Bongo (hands and body change owner
  together), Twinrova (both stages, once her merge was shared), Ganon (both halves).
- **Fixed:** Twinrova's merge (`SageOfSpirit_BossChange`) played in one game only, so the other had no Twinrova;
  every boss's single shots are split shots now; every enemy takes turns and leaves a dead or paused owner at once.
- **The boss rush is not harder by itself:** the bosses are the same actors with the same placement parameters as in
  their dungeons (Phantom Ganon's differ only in `DefaultDungeonRoomIndex`), and no parameter table names the rush;
  only the rush rooms' own logic graphs do. Co-op's scaling applies the same to both.
- **King Dodongo in his rush stage stays in `Wait`** with one player alone too (a single-game run): not co-op. His
  stage's logic (`DodongoStage_497d`) makes him appear through `DreamWorld_BossAppear` from a player's area trigger.
- **Volvagia at 2 players is very hard standing still:** both test Links reached 0 life several times in her fire
  (her breath and floor fire are each game's own, so every player is attacked). Worth a look in the difficulty
  review.
- **Not placed from the test saves:** Barinade and Ganondorf. Not the saves: the warp (boss-route-01112, below).

### Boss rush stages reached by a warp (boss-route-01112, 2026-11-23)

The game's own rematch (`DreamBossStage`'s `Dream_Navi_03` / `NaviHint_Rematch_Sub`, through
`SubEvent_AllBossBattle:BossStageEnterBase`) changes to a stage with three arguments: `NextBanc`, `NextStartPos`
(`<Boss>Stage`, the start point the autotest's `warp` uses too) and `BootEventName`, the event played on arrival. The
autotest's `warp` (and the module's own warp, `coop_testinput.cpp` Warp) writes only the scene and the start point, so
no boot event plays. Writing `Sequence_ReservedBootEventName` into the request flags does not help: the game never
played it on that path (docs/scenes.md, #197). Each boss's `DreamBossStage_Rematch_<Boss>_Start` turns
`DreamWorld_BossAppear` on and calls `EventTriggerSetWasAppearInEvent` on the boss. The stage's root logic makes an
event-appear boss (`IsIntendedForEventAppear`) from a player in its area AND `DreamWorld_BossAppear`.
Most stages also have an asker of their own for the boss's appear event, so their boss comes without the boot event.
Two have none, so a warp leaves them empty:

| Stage (the autotest warps there) | The rematch's boot event | Appear asker in the stage | After a warp |
| --- | --- | --- | --- |
| GohmaStage | `InsideTheDekuTree_BossAppear` | (Gohma is not event-appear) | placed |
| DodongoStage | `Get_StoneOfFire_AppearBoss` | `Get_StoneOfFire_AppearBoss` | placed, stays in `Wait` (above) |
| BarinadeStage | `DreamBossStage_Rematch_Barinade_Start` | none | **no boss** |
| PhantomGanonStage | `ForestTemple_SageOfForest_PhantomGanonAppearance` | the same | placed |
| VolvagiaStage | `SageOfFire_BossAppear` | the same | placed |
| MorphaStage | `Demo_SageOfWater_BossAppears` | the same | placed |
| BongoBongoStage | `ShadowTemple_BossAppear` | the same | placed |
| TwinrovaStage | `SageOfSpirit_BossStart` | the same (Twinrova herself is not event-appear) | placed |
| GanondorfStage | `DreamBossStage_Rematch_Ganondorf_Start` | none | **no boss** |
| GanonStage | `InsideGanonCastle_Dungeon_BossAppear_2` | the same | placed |

The full boss rush (`BossRush_01..03`, `BossRushBossStageExitSuccess*`) boots every stage with
`DreamBossStage_Rematch_TimeAppear` instead. So the routes `hs-barinade-native` and `hs-ganondorf-native` ask the
rematch's boot event after the warp with the test step `event NAME` (docs/testing.md). Not a co-op bug: a player
reaches these stages only through the game's own rematch, which plays the boot event. Open, not changed:
`/teleport` into a boss rush stage arrives with the plain `Dm_SY_BancChangeArrive` (`CoopTeleport::ArrivalEvent`).
The target refuses while it fights (`cannot_warp`) or plays an event (`busy`), and after the boss is beaten the
plain arrival is right; the rematch's boot event there would make a beaten boss appear again. Only a player who
teleports in after the target's arrival but before its fight starts would get a stage without Barinade or Ganondorf.
That needs a game check before any change.

## Whole-game survey (2026-11-21): every enemy, room event and push puzzle

Three surveys of the romfs (every map, actor pack and event flow) for places tonight's fixes apply. Applied without
a game run (unit tests only), for players to check:

| What | Where it went | Check in a game |
| --- | --- | --- |
| Never mid-attack: no enemy changes owner by a chase, the near rule or a nearer player while its owner's attack runs (a grab or hold stays on its victim), at most 8 s | server `attack_hold_max_us`, `mid_attack` | B hits a Like Like holding A: A freed, A moves after |
| Not applied (geno-fix-0119): boss-style turns for one-on-one fighters (Iron Knuckles, Poe sisters Amy/Beth/Joelle, Stalfos, Lizalfos, Dinolfos, white Wolfos, the club Moblin). Their AI is a plain enemy's (it chases only its owner's Link), so boss rules would pass them between players: the mob shuttle the owner settled off. They are not bosses: the kinds in the list above take the plain-enemy turns, with caps | none: they are plain enemies | no "boss turns:" lines for them; "enemy turns" for the listed kinds |
| Packs under one owner: Lizalfos/Dinolfos, Stalfos and Wolfos of one family within 25 m are one group (root: the lowest id), so their teamwork (messages between their AIs: `IsRequestingCoop`, `IsDisableMeleeBattle`...) runs whole in one game (never the boss bit: plain enemies, no turns; geno-fix-0119) | `PackFamily` in `GroupsOf` | one owner for both of a pair; one attacks at a time |
| Anubis keeps its target (it mirrors the player moving it) | `KeepsTarget` in `Sync::StateOf` | the mirror follows one player |
| Ganon bound for the last blow (`InsideGanonCastle_Dungeon_BossBind0`) shared like the other stage changes | `coop_boss_scenes` entry 12 | both games' Ganon bound |
| The Flare Dancer's fireballs split | `kSplit` | each player gets their own fire |
| The Poe's fireball (`PoeHyrule_Bullet_*`) split | `kSplit` | each player gets their own fireball; Gohma's eggs and Volvagia's rocks are not shots (minions / each game's own), so not on the list |
| The Goron City statue's moves shared | `IsMovable` | both see it pushed |
| Capstans' turns shared (Spirit Temple mirrors, Shadow Temple room 1 statue) | `IsCapstan` shifters | the turn shows; the beam and the "correct" check in the game that follows |
| Per-player room flags no longer shared: the Dark Link rooms' passage flags, the Shadow lifts' crush flag | `coop_dungeon.cpp` | B in room 22/23 while A passes a Dark Link door; B on the boat while A is crushed |

Found and left as they are: Octorok and Deku Scrub shots stay shared (the player shot at sends them back); the
Wallmaster carry-back and the Gerudo Fortress loss are per player; every block puzzle's answer counter is shared;
no other actor reads its state only at load (the turning floor's fix fits nowhere else); no other event turns a
room under a player (the hallway block fits nowhere else); the water level stays a change for everyone.

Still to design (need a game run first):
- Redead and Gibdo (row 230, enemies-01110): the scream froze only the owner's Link. Read from the romfs: the
  scream is the Redead's own sensor attack (`Redead.action.sleepparalysis`: `ExecuteSensorHitSetupAttack`, AS node
  `Shout`/`CryStanding`) on its AI's target, which is only its own game's Link; the player takes it as a hit and
  runs its own `SleepParalysis` reaction (Player ConditionParam: 210 frames, 120 invincible). Its reach is the
  Redead's RedeadParam: `ParalysisEnableDistMax` 5.5 m, `ParalysisEnableAngleDiff` 45 degrees (the same in town;
  the Gibdo's param has the Redead's as its parent). Now: the owner's game reads each new hit on its own Link (its
  Life's last hit id) with its attacker; a hit from its own Redead/Gibdo while that one plays the scream (or one
  that took no life outside the bite's `Attack_*`) goes in that enemy's samples as object component 22 `strike`
  (its kind words). Each other game whose Link stands in that reach of its copy gives its own Link that hit with
  no life (`HurtOurLinkNative`, as PvP's no-life kinds). Log lines `coop: objects: scream: ...` on both sides.
  The bite is not shared (the other Links are not held). Unit tests only; to check in a game: B within 5 m in
  front of a Redead A owns, A walks up until it screams: both Links freeze. (Geno's probe saw no scream in 50 s at
  4 m: the scream needs the Redead to have noticed its target and face it within 45 degrees.)
- Meg (Forest Temple; row 231, enemies-01110): her decoys (`Enemy_MiddleBoss_Poe_Meg_Dummy`, no BSA, MaxLife 1,
  their own AI that goes to the seat Meg's message names: `ExecutePoeMegMessageReceiver`, `MegDummy_SeatId`) are
  made anew each cycle by each game's Meg, which rolls its own layout, and got ids by order (`SceneSpawnId`), so
  three made in one frame matched differently between games. Now (Geno's MinionMaker idea) `MinionMaker` maps the
  decoy to Meg: only her owner's game keeps its decoys and shares them (made ids, as Gohma's eggs); a copy game
  deletes its own and makes the owner's, so every game shows the owner's layout. His worry (a copy's Meg remaking
  them in a loop) is logged for every boss minion: more than `kMinionLoopMax` (12) of one minion deleted within
  3 s in one game gives one `minions: ... (a loop): still deleted, the owner's kept` line a scene; ours stay
  deleted (matching them by order again would bring row 231 back and show the owner's decoys beside ours). A copy's
  decoy made on the seat of an owner's decoy being made waits up to `kCreateWaitUs` (it may be the director's copy)
  and goes once the copy is bound. A turn mid-cycle: the decoys made so far stay their maker's (made ids); those
  made from then on are the new owner's to share. Unit tests only; to check in a game: B watches A's Meg split: the same four
  places on both screens; no `a loop` line.
- Dead Hand (row 232, enemies-01110): his hands were boss parts of him (`PartRules` kSummoned), so they followed
  his owner and grabbed only that player. They are placed enemies with their own AI, BSA and perception
  (`DeadHand_Hand.action.basicattack` grabs the target it perceives: its own game's Link), so they are plain
  enemies now: each goes to its nearest player, whose game grabs that player. Dead Hand stays a boss by name
  (`IsBossOrPart`). A grab tells its own game's Dead Hand (`OneShotDeadHandHandSendMessage` `MessageAppear`); he
  rises for it where he is owned. A game whose own hand holds its own Link lists Dead Hand with
  `object_presence::grabbed_here` (a `grab:` log line), and the server hands him to that game once his attack in
  his owner's game has ended (`Session::grab_owner`, `boss grab:` server line, `boss_to_grabbed`), unless his
  owner's Link is held too (then his turns pass him on). The reverse (he sinks or is hit, and his hands let go): his
  own game's AI tells its own hands; a hand owned by another game is a copy there and follows its owner's motion, so
  the hand that holds a Link is in the same game as Dead Hand once the grab rule has moved him, and his own message
  reaches it. Unit tests only;
  to check in a game: A and B each near a different hand: both grabbed; Dead Hand rises for each in turn.
- Water Temple and others (row 233, enemies-01110: probe): the dungeon pieces whose `Presence.FlagName` is a
  shared flag are now listed from the romfs (`tools/puppet_pack/presence_gates.py` ->
  `lichii/hook/coop_presence_gates.inc`: 24 rows, 12 flags: the Water Temple's planes, waterfall, Room22 shutter
  and air wall; the Shadow tower's pillar, rubble and altar steps; Bottom of the Well's water; the Forest Temple's
  room 7 water and elevator; two Ice Cavern pots and their red ice; a Jabu-Jabu air wall; all `IsCheckLazy`
  false). Whether the game takes such a piece away or puts it in when the flag changes in play, or only at the
  next load, is the live check, and no fix is made before it (deleting or making a placement live is proven for
  enemies only, not for terrain collision). Each game logs `coop: objects: presence: <flag> (<area>) went 1, now:
  <piece> wanted|unwanted (N of M here) ...` when one of those flags changes, and again 3 s later. Run: Water
  Temple, A raises or lowers the water at a symbol while B stands in the central room: the owner's lines show
  what a game of one does, B's whether the same happens from the shared flag alone.
- Shadow Temple's falling pillar (`Dm_ShadowTemple_0015`): in the probe's rows above (TowerBreak groups).
- Volvagia's falling rocks (row 234, enemies-01110, code read): made by the arena (`Obj_FallingRockManager_A_03`,
  a pool of `Obj_FallingRock_A_06`), aimed at the local Link (`QueryDungeonGetPlayerPos`), switched on by
  Volvagia's `FallRockActivate` / `FallRockEffectActivate` plugs. No co-op rule matches `Obj_FallingRock_*` (not a
  breakable, movable, faller or enemy), so each game drops its own rocks at its own Link wherever its arena is on.
  What is left is whether a copy game's Volvagia (native boss sync: the owner's verbs, its own action modules)
  switches its arena on: a `coop: objects: rocks: N new falling rocks` line, at most every 5 s, now shows it per
  game. To check in a game: both logs show rock lines during her rock attack, the owner's and the other's.

## Order of work

1. **Turns between attacks** (Dauro's `boss-turns-0119`, merged in our branch): prove in every boss's every stage
   with two games (proof runs per boss).
2. **Turn length per boss** (every attack for Dodongo's roll, Volvagia's flight, Morpha's grab; every second for
   the long ones), a server table.
3. **Split shot** for Phantom Ganon's and Ganondorf's ball, then Volvagia's rocks; half split as a setting.
4. **Part targets** for Bongo Bongo's hands, Twinrova's sisters, Morpha's tentacles, Barinade's tentacles.

## Testing every stage

Each boss gets a proof run that walks it through every stage with two games: the test `hit` command takes it to
each stage's life (as `hs-boss-turns-pg` takes Phantom Ganon 42 -> 12 into the rally), both players watch it act
there for a minute (turns, its attacks at each player), then the kill. Checked per stage: the same move on both
screens, an attack at each player, a turn at an attack's end, no stall, one death.

### A copy's death after its owner's kill (enemies-dying-01111)
A copy boss never has its life written. Once its owner's boss is dead, the copy's remaining life goes once into
its own Life step (direct), and the game runs its own death. When that happens:
- A boss with a boss room (`CoopBoss::Rooms`): when the director's outro is on in its area (`SetDyingBosses`).
  The area is the room's dungeon scene, or the director's own area (`Director::DeathBegunHere`: the starter's
  scene near the starter), so the boss rush's stages (`DodongoStage`, `GohmaStage` ...) count too.
- Every other boss or part (mini-bosses: Meg, Dead Hand, Dark Link, Big Octo ...; Ganondorf and Ganon, who have no
  room): as soon as its owner says it is dead (life 0 in its samples, or its dead remove). No director names
  those dying.
- After that, the owner's life-0 samples that keep coming are the same death: no killing blow is replayed again.
  Before, each one was refused by the dying copy and timed out ("a hit the boss's game did not take"), about 50
  times in run 20261122-092813. Doubled effects are guarded elsewhere: one death cutscene per game
  (`refuse_deaths`, in the director's area), and an event-result kill trigger waits only while its event has not
  played.

## Mini-bosses (bsc-miniboss-read, phase 3 read gate, 2026-12-10)

Read from the romfs (Pack/Actor + AINB dump; tools and raw dumps: coord-multiplayer reports/bsc-miniboss-read-tools/:
an.txt = writers, refs.txt = every module naming a key). A "W" is an ExecuteBlackboardSet node (module[node], /Once =
ExecuteOnce=True). "Row?" says what phase 4 may add; an empty cell = nothing proven. All of these are bosses by name
(`IsBossOrPart`), so held life, one death, hits whole and boss turns already apply.

| Mini-boss | Parts (ActorHolder / Shooter) | Shots | Keys with a writer read by another module (row candidates) | Events / flags | Row? |
|---|---|---|---|---|---|
| Big Octo (Jabu) | Shabom_BigOctoChild (max 24, kSummoned), _Attention (in PartRules) | Shabom made by ExecuteBigOcto*ShabomShoot (minions, not Shooter) | RotateFrontCount s32 (interruptboomerang[35], action.root[7]); IsSpinAttackStun (interruptboomerang[6]/[36], action.root[11], spin[8]); IsWarpRequest (interruptboomerang[47], LandBattle actionseq[16]); IsLogicRotate / IsLogicReverseRotate (run[18]-[22], read utility.root: the way round) | death event in its own event.root; flags InsideJabuJabuBelly_MiddleBoss_BigOcto_NormalRotation, Get_StoneOfWater_BigOctoDefeat (coop_dungeon) | no kKeys row: RotateFrontCount NOT proven (only constant Sets, no AI reader; node check below). IsLogicRotate / IsLogicReverseRotate dropped (node check below) |
| Dark Link (Water) | EffectLocater (Shooter, max 1, in PartRules) | InterruptSmash ExecuteShooterPrepare[2]/OneShotShooterShoot[3]; appearpreberserk sleep[52] | IsPlayedBerserkStartAnim /Once (action.root[76], utility.root[7]); IsEnabledArmor (action.root[108], brain.root[53]); IsAllowRideJump /Once (ridejump[12], utility.root[34]/[39]/[40]); CurrentAttackStickInputType (Charge[9], action.root[103], brain.root[12]). Player* keys mirror ITS game's Link (per game, never carried) | WaterTemple_DarkLink_* flags + kill trigger IsDeathEventPlay (coop_event_result) | kKeys: IsPlayedBerserkStartAnim (IsEnabledArmor dropped, node check below); shooter-table row for the EffectLocater shot NOT proven (no copy log) |
| Flare Dancer (Fire) | FireBody (in PartRules) | FireBody's ExecuteFlareDancerShootFireBall: FlareDancer_Bullet_ (kShots + kSplit already) | RideOffLife s32 /Once (utility.root[25], read interruptsmallhit, Escape actionseq: life the phase began at, as Gohma GroundModeEnterLife); IsAfterRideOffSetUp (action.root[31], utility.root[32]/Once, fall[16], interruptstruggle[8]/Once); IsBeganRun (RideFireBody run[7]/Once, LandBattle actionseq[12]). FireBody ColorType / CurrentBattlePhase: no writer in its AI | FireTemple_Room03/24_FlareDancerisDead | kKeys: RideOffLife, IsAfterRideOffSetUp |
| Gerudo thief (Fortress, 4 packs, same AI) | none | none | IsRequestSpinAttack /Once (utility.root[5], LandBattle actionseq[28]); IsRequestArrestEvent /Once (LargeAttack[3], read brain.root) | EventStartParameters: Arrest = GerudoFortress_MiddleBossLose, Death = GerudoFortress_MiddleBossDefeat_01 (_Dream); InterruptDie OneShotSetNonStructGameDataBool[1] writes the placement's BoolGameDataRecordingDeath. Neither event name is in our code | kKeys: IsRequestSpinAttack. Arrest (a loss event of ONE Link) = per player: no row, needs its own design |
| Iron Knuckle (Nabooru) | none | none | HasArmor (Enemy_IronKnuckle InterruptSmallHit[10], read LandBattle actionseq) | Die = SageOfSpirit_MiddleBossEnd (coop_quest, coop_dungeon know it) | kKeys: HasArmor |
| Lizalfos (Dodongo, a pair) | none | none | BasicAttackNotHitCount s32 /Once (BasicAttack[14]/[25], Jump[18], read InterruptRepelled). Pair: Lizalfos.action.CoopSwitch sends OneShotSendEnemyCoopWriteBlackboardBoolMessage ([4],[7],[38],[53]) that writes the PARTNER's IsReceivedCoopAttackMessage / IsReceivedCoopStandbyMessage (no writer in its own AI) | kill triggers DodongoCavern_Gimmick_DefeatLizalfos01/02 | kKeys: BasicAttackNotHitCount. Pair with two owners: the message lands on a copy (gap, NOT proven in a game; one owner for both = mechanism question, logged as DESIGN QUESTION; no row in phase 4) |
| Meg (Forest) | Poe_Meg_Dummy (in PartRules, MinionMaker) | none | PoeSisters_ComboAttackNum s32 /Once (action.root[78], read InterruptRepelled); PoeMeg_IsCried /Once (action.root[38], read ReturnFromEventAI); PoeMeg_IsBattleDisabledUntilAppear (LandBattle actionseq[70], ReturnFromEventAI[0]/Once) | EventStartParameters empty; EventMiddleBossMegDummyRequestDeath; ForestTemple_SageOfForest_Appearance_Enemy_MiddleBoss_Poe_Meg | kKeys: PoeSisters_ComboAttackNum, PoeMeg_IsCried |
| Dead Hand (Shadow, Well) | none in his ActorHolder of parts; hands are plain enemies (row 232) | none | DeadHand_LandBattleBeginningLife s32 /Once (brain.landbattle[5], read interruptsmallhit); IsForceCancelSleepHoldActor /Once (escape[10], brain.hide[9]/[13]) | appear[18] OneShotSetGameDataBool; ShadowTemple_Level_Room_B1F_D_Defeat_DeadHand; BottomOfTheWell_08_Enemy_WipedOut (kill trigger) | kKeys: DeadHand_LandBattleBeginningLife |

Node-level check of the row candidates (COMMAND trees of the dump; the dump shows linked inputs but not constant
values, so "true/false" of a Set is not read, only where and when it runs):
- Kept (state a new owner cannot rebuild from place or anim): DarkLink IsPlayedBerserkStartAnim (/Once in GetAngry
  Update[76] and utility Root[7], beside IsBerserk); FlareDancer RideOffLife (/Once := QueryActorLife[26], snapshot) and
  IsAfterRideOffSetUp (InterruptDownDamage[31], fall[16], interruptstruggle Enter[8], utility[32]: phase flag); GerudoThief
  IsRequestSpinAttack (utility Root[5] /Once at start; LandBattle[28] /Once deep under SelectorGameBalanceAttackPermission:
  an attack choice); IronKnuckle HasArmor (InterruptSmallHit[10] on a hit: armor state); Lizalfos BasicAttackNotHitCount
  (BasicAttack Leave[14]/[25] hit or miss, Jump Enter[18]: counter); Meg PoeMeg_IsCried (/Once in Cower[38]) and
  PoeSisters_ComboAttackNum (/Once := QueryMathAddS32[79] in BasicAttack:ComboAttack); DeadHand
  DeadHand_LandBattleBeginningLife (/Once on landbattle Enter := QueryGetLife[6], snapshot, as Gohma GroundModeEnterLife).
- Dropped: BigOcto IsLogicRotate / IsLogicReverseRotate (set on Enter/Leave of the Bigger/Smaller branch of
  SelectorMathCompareFloat[14] over QueryBigOctoCalcCircle[16]: the way round follows from place and target, set again on
  every Run by the new owner); DarkLink IsEnabledArmor (brain Root Update[53] sets it EVERY frame from
  QueryLogicalConjunction[55]; the Wait:Chance Enter[108] write is per action: a new owner's brain sets it on its first frame).
- NOT proven (no row): BigOcto RotateFrontCount (s32, InitVal 0). Its only writers are two Sets with no linked input (constants):
  interruptboomerang Update[35] under the if_true of SelectorMathLessOrEqualS32[32], and action.root InterruptWeakPointHit[7].
  QueryMathAddS32[38] feeds local SumLife[39], not this key. No AINB node reads it (refs.txt: only the writers name it), and no
  incrementer is in the dumps (a C++ ExecuteBigOcto* node may use it; not shown). A key the AI sets only to constants and
  never reads is not shown to be state a new owner cannot rebuild.

Not carried anywhere: F32 / Vec3 keys (MoveRadius, StartJumpPos, CorePos, MoveCenterPos ...: from place, or no
carried kind), one-module triggers (WasQuickGuarded, IsWeakPointOpen, IsEscape), keys with no writer.

## Who asks which scene (design-boss-event-flag-0142 phase 0, 2026-12-12)

Every boss below starts its scenes through the shared AI module `BossCommon.StartEvent` (one instance per scene, its
`EventParamKey` picks a row of the pack's `DungeonBossCommonParam` `EventStartParameters`). Read from the romfs packs
with the design's dump tool (dump.py over every `Enemy_DungeonBoss_*` and `Enemy_MiddleBoss_*` pack) and the
blackboard binding of the module's inputs.

How the module asks (the same file for every boss; `AI/BossCommon.StartEvent.module.ainb`, global):
- Enter: `EventStartConditionType` and `EventName` from `QueryBossCommonGetEventStartParam`, `IsRequestEvent` set false.
- Update: `EventRequestCommon.module`. While its event is not triggered, the start condition (`EventStartCondition` =
  `EventStartConditionType`) sets `IsRequestEvent` true (met) or false (not met), each `ExecuteOnce`.
- **The reader (N1):** `EventRequestCommon`'s input `EventRequestTrigger` is bound to the module's blackboard bool 0
  (flags 0x80000000), and `IsRequestEvent` is that blackboard's only bool. Inside `EventRequestCommon`, a true
  `EventRequestTrigger` enters `SimpleRequestEvent.module` (the request itself); false sets the request state and
  reports `EventNotTriggered`. No other AI file of the 30 packs names `IsRequestEvent`.
- So the flag up IS the boss's ask, read by its own request node every frame the module runs. A write from outside
  can only start a request while the boss's brain runs that `StartEvent` instance (its parent picks it, below), and
  the condition node writes the flag again only when its branch is entered anew (`ExecuteOnce`). Whether an outside
  write then starts the request in game is phase 1's proof (design N1 fallback: gate only, no forcing).
- After the request: `EventFinished` sets the flag false and outputs `IsRequestedEvent` to the parent; while the event
  plays, `QueryIsPlayingMainEvent` true also outputs `IsRequestedEvent`.

| Actor | EventParamKey (parent) | EventSettingParam (Work/Event/EventSetting/...) | Start condition type |
|---|---|---|---|
| Enemy_DungeonBoss_Gohma | Appear (brain.root [10], when brain verb attribute off; met = `IsMetConditinEventOne` from brain.wander) | InsideTheDekuTree_BossAppear | 541910881 |
| Enemy_DungeonBoss_Gohma | Die (brain.root [17], brain verb attribute on) | InsideTheDekuTree_BossDie (dream: ..._BossDie_DreamWorld) | 2204074072 |
| Enemy_DungeonBoss_Dodongo | Die (brain.root [6]) | Get_StoneOfFire_DefeatBoss | 2204074072 |
| Enemy_DungeonBoss_Barinade | Die (brain.root [1]) | Get_StoneOfWater_DestroyBoss | 2204074072 |
| Enemy_DungeonBoss_PhantomGanon | Die (brain.root [7]) | ForestTemple_SageOfForest_PhantomGanonDefeat | 2204074072 |
| Enemy_DungeonBoss_Volvagia | Die (brain.root [1]) | SageOfFire_DefeatBoss | 2204074072 |
| Enemy_DungeonBoss_Morpha | Die (brain.root [4]) | Demo_SageOfWater_BossDefeat | 2204074072 |
| Enemy_DungeonBoss_BongoBongo | Die (brain.root [4]) | ShadowTemple_BossWin | 2204074072 |
| Enemy_DungeonBoss_Kotake / _Koume | MiddleDemo (Kotake.utility.root [8]; its `IsRequestedEvent` asks the die step rate) | SageOfSpirit_BossChange (the sisters' merge) | 541910881 |
| Enemy_DungeonBoss_Twinrova | Die (brain.root [7]) | SageOfSpirit_BossEnd | 2204074072 |
| Enemy_DungeonBoss_Ganondorf | Die (brain.root [7]) | InsideGanonCastle_Dungeon_BossDie_1 | 2204074072 |
| Enemy_DungeonBoss_Ganon | Die (brain.root [12]) | InsideGanonCastle_Dungeon_Boss_GetMasterSword (life 1 %); Ganon_SecondHalfBattle pack: InsideGanonCastle_Dungeon_BossDie_2 | 2204074072 |
| Enemy_DungeonBoss_Ganon | MiddleDemo (brain.root [33]; its Leave sets `DungeonBossGanon_IsRequestedMiddleDemo`) | InsideGanonCastle_Dungeon_BossBind0 (only in the Ganon_SecondHalfBattle pack's param) | 541910881 |
| Enemy_MiddleBoss_GerudoThief (_02, _03, _04) | Arrest (brain.root [6]) | GerudoFortress_MiddleBossLose (_02, _03) | 541910881 |
| Enemy_MiddleBoss_GerudoThief (_02, _03, _04) | Death (brain.root [9]) | GerudoFortress_MiddleBossDefeat_01 (_02, _03; dream: _Dream) | 2204074072 |
| Enemy_MiddleBoss_IronKnuckle_Nabooru | Die (brain.root [2]) | SageOfSpirit_MiddleBossEnd | 2204074072 |

What the table settles for the later phases:
- N2: every dungeon boss asks its **death** here (phase 1's scope). **Phase changes** through the module are only the
  sisters' merge (Kotake/Koume MiddleDemo) and Ganon's MiddleDemo; Bongo Bongo's and Ganondorf's packs have no
  phase-change `StartEvent` (their only row is Die), so phase 2's Bongo Bongo and Ganondorf rows need another source
  or drop. **Appear** asked by the boss itself: Gohma only. Volvagia's pack has an Appear row
  (Dm_FireTemple_BossIn) but no `StartEvent` instance uses it (her appear is the door's event).
- N4: of the mini-bosses only the Gerudo thieves and Nabooru's Iron Knuckle use the module; BigOcto, Dark Link,
  Flare Dancer, Lizalfos and the Poe sisters have no `EventStartParameters` and no `StartEvent`.
- N3 (a refused request asked again every frame, the flag up until taken) is read from the "boss ask:" lines below.

The log (always on in a session, owner and copy alike; nothing in Solo): `coop: boss ask: <actor> IsRequestEvent 0->1
owner|copy p<owner>: wrap saw '<request>' (<EventParamKey>) asked Nx, refused Mx, taken after T ms|not taken; flag up
until taken|still up|fell after T ms; rises R, other requests K (first '<name>')`, or "the wrap saw no request of its
scenes in 10 s". One line per rise, at the take or 10 s after the rise. The flag is read each frame by the brain-state
table (`CoopBrainState::kAskKeys`), the requests are the wrap's (`CoopLiveEvents::GameRequests`), the pairing is
`CoopBossWatch::Asks` (tests/lichii/boss_watch_test.cpp).
