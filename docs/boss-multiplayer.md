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
- **Never from an owner whose game still runs the boss's stun** (rows 1114 1116 1138 1139, v0.14.2: King Dodongo lay `Down` 25 s at one life, nobody's hit taking any, until the stall check's re-choice). His `Down` after a bomb is his owner's own interrupt (`DungeonBossDodongo.action.interruptweakpointhit.module.ainb`): its chance time counter ends it after 180 frames, 130 after the first hit, +120 (`DungeonBossCommonParam` `ChanceTimeParameters`), and only while it runs does a hit take life. A game given him in it never ran that interrupt: no chance time there (no hit takes life) and nothing ends it. Now a boss whose owner's samples show its stun (`anim::IsStun`: `Down*`, `Stun*`, `Fall*`, `Faint*`) stays with a downed or dead owner whose game still runs it, as a roll does, until it ends, at most `boss_stun_hold_max_us` (12 s; 0 off); log once a stun `boss stun: <actor> of player N lies in its stun in its owner's game (<why>): no hand-over until its own chance time ends`, stat `boss_kept_mid_stun`. A loading, paused, own-cutscene or gone owner hands him over at once; the hook then makes a copy made ours in its old owner's stun choose again at once (`PlanMadeOurs` `in_stun`, log `made ours in its old owner's stun ('Down'): our AI never ran that stun, so it chooses again`), instead of starting the old owner's move over under the stun or going on. A copy's own stun (its own bomb) stays its own time (row 169). Tests: `session_test.cpp`, `boss_native_test.cpp` (fix-kd-down-stall-0144).
- **A stun on a copy refused for a moment is asked again** (issues 150, 437: Gohma stunned with her eye open in one game and guarded in the other, King Dodongo down in one game and still moving in the other, hits that do not land). A stun on a copy (a seed in Gohma's eye, a bomb King Dodongo ate in that game) is in the stunner's game only; its DAMAGE 0 asks the server for the boss. Refused by the 1 s `stun_handover_cooldown_us` after a change of owner (a turn passes at every attack's end, so this is common) or by another hand-over still waiting, it was dropped: the stunner's boss lay stunned while the owner's moved on, and the stunner's hits were judged by an owner whose boss had no chance time. Now such a stun is kept (`Object::stun_retry`) and asked again once that term ends, within `boss_stun_retry_us` (1.5 s; 0 off), inside the copy's late window (its own stun's asks are made late as the new owner's, `kHitLateSteps`). Not asked again when the owner's own boss shows a stun too (both games agree: a change of owner would cut it), when it is the stunner's already, in the boss's finish, or when the stunner turns unfit (busy, not loaded, not begun). The `boss fight:` line adds `refused stuns asked again: given N, owner stunned too N, lapsed N`; a lapse logs `boss stun: <actor> in <scene>: player N's stun was not handed over within 1500 ms (<why>)`. Every boss with a stun takes this path (Gohma, King Dodongo, Barinade, Phantom Ganon, Bongo Bongo, Twinrova, Big Octo and the mid-bosses); Dark Link's mirror stun never asks. Tests: `session_test.cpp` (fix-boss-sync-0144).
- **King Dodongo's stun stays with his owner** (fix-dodongo-roll-0144, issue 437: "goes down but still moves or is undamageable", and his roll that never ends). A bomb he eats in a copy's game only (the bomb reaches his mouth there and not in his owner's game) stunned him in that game alone, and its DAMAGE 0 handed him to that player, also mid-roll or mid-move (no turn rule holds a stun's hand-over). The new owner's body lay where its copy ate the bomb while the move state put in (his roll corner and target place, CoopBrainState) was the old owner's, so his next roll from there aimed across the lava pit, where no wall ends it (`ours held 'Rolling_Loop' ... 25 s with no hit`). His row in `server/boss_turns.hpp` now has `stun_stays` (one owner for the fight; a hit on a copy goes to the owner, who decides): the stun is not handed over and not asked again; its DAMAGE 0 with the stun's hit record still goes to the owner, whose game replays it in its own AI (`ReplayStuns`), and every copy follows his owner's Down. Log once a fight: `boss stun: Enemy_DungeonBoss_Dodongo in <scene>: player N's stun stays with its owner player M (one owner for the fight): the owner's game replays it`; stat `boss_stun_kept`; the `boss fight:` line adds `kept with the owner N`. Way back: `boss_turn_table = false` (every boss the default row). The stall guard (row 149) stays as the last guard. Tests: `session_test.cpp` (fix-dodongo-roll-0144, 2 and 3 players), `boss_parts_test.cpp`.
- **An item's stun is started in the owner's game by its own condition** (fix-boss-guest-stun-0152). The replayed hit record alone never stunned Big Octo: the boomerang, hookshot, hammer, nut and light arrow stun by a bad condition. The stun's DAMAGE 0 now names the item and the owner's game starts that condition on its boss, once. King Dodongo's bomb is not one of them: his owner's game takes the bomb itself for his mouth ([dungeons-boss.md](dungeons-boss.md)). Per boss: [dungeons-boss.md](dungeons-boss.md), "An item's stun is a condition". Not yet seen in game.
- **A steered boss stays with its first fighter for every stun** (design-boss-sync-plus-0151 E1, owner rc-0151-2: "the boss stays with the player who fights it first; no broken boss"). Since design-boss-owner-model P3 a stun by a copy with its hit record stays with the owner, who replays it; one WITHOUT a record (an older game, a weak-point hit that moved no hit id) still handed the boss to the stunner mid-move. For a steered boss (`TurnRule::steered`: Gohma, King Dodongo, Barinade, Volvagia, Ganon) that hand-over is off too (`SessionConfig::boss_steered_stun_stays`): its DAMAGE 0 goes to the owner, nothing is replayed (stat `boss_stun_kept_unreplayed`), the boss keeps its owner. The leave, pause, down and death hand-overs and Twinrova's and Bongo Bongo's turns are kept; Since design-boss-takeover-stuck-0153 P1 every other boss and mini-boss (Lizalfos, Flare Dancer, Phantom Ganon, Morpha, ...) keeps its owner the same way once its fight began under one owner (`boss_one_owner`, `Session::begun_fight`); before the fight, and once it ended or stood still, such a stun still hands an unsteered one to the stunner. The `boss fight:` line says how many were lost (`no hit record, lost N`). Way back: `LICHII_COOP_BOSS_STUN_HANDOVER=1` in the host's environment (coop_server and the in-game host). Tests: `session_test.cpp` (design-boss-sync-plus-0151 E1), `objects_test.cpp` (every boss part's zero-life hit goes to its owner with its record).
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

## The same for all, and per player (boss-sync-complete, closed in 0.15.0)

- **The same in every game**: the boss's place, animation, attack phase, parts, life bar and refills, stun and hit
  reactions, the parts' deaths, the room's doors, and the intro and death (each game plays its own copy of the event,
  started together). Every player gets the heart container and the blue warp.
- **Each player's own, at the same moment**: single aimed shots (split: each player dodges their own), Volvagia's
  breath and rocks, Phantom Ganon's bolt and ball, Barinade's beam. The owner's attack starts them; each game makes
  its own copy aimed at its own Link.
- **How to check a fight** (two players or more, then `/bugreport` from each game): a guest's log has one
  `boss watch: <boss> end died: drifts anim=N verb=N life=N parts=N worst=<kind> <ms> ms (ours=<a> owner=<b>)
  intro=yes outro=yes beaten=yes` line. All counts 0: the fight was the same on both screens; a count names what
  differed. A verb drift's values also say ` partner owner=<c>` when another copy of the same name is in the fight
  (a pair: the Lizalfos; ours = c means the copy took its partner's verb) and ` put back <n>` (how often our game
  put its verb back to the owner's: 0 = the owner's change came late, or the 5 put-backs per owner state were
  already used up; 1+ = the copy changed on its own). From 0.15.0
  only this end line is written (no line per drift). `intro=late`: that game came into the
  fight after its start (joined or reconnected mid-fight). A mini-boss's line has no intro/outro/beaten fields (no
  events of its own). The host's log has `boss end: <dungeon> (boss N): players N intro N outro N beaten N`, with
  ` away N` for players out of the room at the death (walked out, died out of it, passed through): they are never
  "missing". A `missing ... from player N` line names a player who was in the fight and whose game did not say that
  scene. The line waits while such a player is still in a cutscene (one player skips the death scene, another watches
  all of it, about 47 s for Queen Gohma), at most 5 minutes after the death. A missing outro says what that game did
  show: `(no cutscene there since the death)` = that player probably got no ending; `(in a cutscene or a talk for N s
  after the death, no end said)` = any event that holds Link counts (a talk, an item get, the warp), so a short N proves
  no death scene, while a long one (about 47 s) is most likely the scene with only its message missing; `(still in a
  cutscene, N s)` = it hangs or is very long. `, dead` and `, loading` are added when that player was so at that
  moment. `, who left now` = that player left while the fight was kept open for its scene.
- **0.15.0 removes three false alarms** of the 0.14.1/0.14.2 reports (892, 896, 898, 959, 973, 999): a game that heard
  another game's defeat first never said its own fight was over ("missing beaten"); a player who had left the room was
  judged ("missing intro, outro, beaten"); a boss let go as its death began was logged "end left". No intro or death
  event name was proven missing, so the scene table (coop_boss_scenes.cpp) is unchanged.
- **Up to 0.15.1 a `missing outro` line (also with `beaten`) is no proof of a lost ending**: the fight was closed 30 s
  after the first player's end, before the end of a player who watched the whole scene could come.

## Tools we have or can build

| Tool | What it does | State |
|---|---|---|
| Turns | the boss fights each player in turn, between attacks | in (proof runs) |
| Turn length | per boss: every attack, every second attack, every N s | in (server table `boss_turns.hpp`; not seen in a game) |
| Split shot | an attack's shot made in **every** game, aimed at that game's own Link: each player gets the ball / the rock / the beam at the same moment | in for every name in `kSplit` (`coop_enemy_shots.cpp`: Phantom Ganon, Twinrova, Ganondorf, Ganon, King Dodongo's fire and more; #308, `CoopEnemyShots::IsSplitShot`); see "Who each boss attack goes at" |
| Half split | a split shot in half the games, the other half the next time (every other attack) | to build on split shot |
| Part targets | a boss of several bodies (Bongo Bongo's hands, Twinrova's sisters, Morpha's tentacles) gives each body its own target player | in for Morpha's tentacles and Twinrova's sisters (own_owner parts, server `boss_parts.hpp` `pick_part_owner`; not seen in a game). Bongo Bongo's hands both follow his body's pick ("Bongo Bongo's hands" below); a player of its own for each hand is not built |
| Stun for all | a stun in one game stuns the boss for everyone (the stun hand-over already moves him to the stunner) | in |

## Boss by boss

### Queen Gohma (Deku Tree, child)
- **Ceiling / wander:** she crawls toward her target and drops eggs. With turns she goes after each player; the
  eggs hatch in every game. Fun: yes, one player stuns the eye with the slingshot, the others slash.
- **Change (Multiplayer fights on, two or more players; not yet seen in a game):** more eggs a drop, and larvae that
  move faster and rest less between jumps. Their jump's wind-up and a bite's damage stay the game's own. By the players
  the fight started with, a straight line between the rows (`lichii/hook/coop_gohma_brood.h`):

  | Players | Eggs a drop (game: 3) | Most eggs and larvae alive | Larva speed | Rest between jumps |
  |---|---|---|---|---|
  | 2 | 8 | 12 | 115% | 85% |
  | 4 | 8 | 12 | 125% | 70% |
  | 8 | 8 | 12 | 135% | 60% |
  | 16 | 8 | 12 | 140% | 50% |

  The game that runs her makes the extra eggs beside each egg she lays, toward a different player each, through the
  spawn director (key bit 53 under a rogue key); the minion rule shares them as hers, so there is no new message, and
  a hand-over does not make a drop's extras twice. At the limit no extra egg is made; her own three always are.
  Eggs and limit do not grow with the players: a guest has 16 copy slots for all shared enemies, and the server takes 16
  spawns at once from one maker, then 2 a second. A rest she shares with the larvae is left as it is.
  Difficulty makes no copies in a boss room, so it does not multiply them. Every game in the fight scales the larva's
  own `MovementParam` and `AttackInterval` values from what they are, and puts them back when she is dead or gone, or
  the session ends. Test: `tests/lichii/gohma_brood_test.cpp`.
- **At her death the extra ones go, her own stay (gohma-larvae-end; seen in one two-game run with a test kill, 2026-12-28):** in the original
  game nothing takes her larvae away when she dies: her own three were still there well after the death scene, solo and
  in co-op, and so were all eight of a multiplayer fight. An extra egg's shared id has bit 44 set (`Sync::kExtraBit`),
  and the larva out of it gets the bit too, so every game can tell them from hers, also after an owner change. In the
  game a larva is first seen in item 0 of its egg's holder, so it is shared by that maker slot and takes the mark from
  the slot's egg id (log `gohma: the larva out of an extra egg is marked extra`); `Sync::Hatch` hands it over only when
  no slot is read. When she is dead, each game takes away the marked eggs and larvae it runs, one each 250 ms, by the game's own
  Life step; the copies follow their owner's death. Co-op stops the drop rolls it can tie to such a
  larva, in every game (`CoopDrops::MakerRow::no_loot`); in that run one Deku seed with no maker found was still seen
  once, in both games. An extra egg is shared only once the spawn director has told which actor it is. With
  the option off, or one player, nothing is marked and nothing goes. Log: `coop: gohma: she is dead: our N extra eggs and
  larvae go, her own M stay`. King Dodongo's babies and the other bosses' helpers are all the game's own: they are left
  as the game leaves them (Bongo Bongo's extra small hands go by their own rule).
- **Her surface on a copy (fix-gohma-walls-0144):** her CCT move state (2 ceiling, 1 climb, 0 ground) is changed by
  her brain, which a copy skips; a copy's body stayed in the ceiling state the whole fight and went through walls
  and into the ceiling, and a game made her owner ran her on it. A copy now follows its owner's move state through
  the game's own change (`CoopMoveState::CopyFollowsOwner`, `CopyPlan`), so a hand-over finds her on the right
  surface. Test: `tests/lichii/brain_state_test.cpp`, "fix-gohma-walls-0144". fix-boss-copy-body-0151: every boss and
  part copy follows the same way (not Dark Link's mirror): with one owner per fight a non-leader's boss is never made
  ours, so its body kept its appear state (King Dodongo inside the floor, a Twinrova sister and Phantom Ganon unseen).
- **Her wait's invincibility (boss-prebattle-0153):** while she waits, her brain holds her invincible by the name
  `PreBattle` (`OneShotLifeSetInvincible`, main+0x8d7520: the list at Life + 0x1c60) and she cannot be locked on
  (`OneShotAttentionSenderChangeValid` false). Only the start step of her brain ends both, when that game's own AI finds
  a target. A copy goes into the fight by its owner's brain verb, so its game never ran the step; made her owner, it
  kept the name through the fight (seen in logs: one name to the end), and the game's damage step refuses every hit
  while a name is there. Now a game made her owner in the fight (brain verb 12 or 15) makes the step's two calls that are
  missing, once each: main+0x8d75e0 takes the name out, main+0x6b9890 puts the lock-on back. Not while she waits, not
  while her event runs here, not on a copy (its owner judges the hits). main+0x8d75e0 empties the whole list when the
  name is in it, so it waits while another name is there too. The step's perception reset is not made (its effect was
  not looked at). Log: `made ours in her fight: her start step never ran here: 'PreBattle' invincibility taken out`.
  Solo: nothing runs. The other bosses (AI files read): the names held between two steps (Bongo Bongo `Interrupt`,
  Morpha `Ride`, the Flare Dancer's) are set and taken out in action or utility steps, not in a brain step that waits for a target.
  When our own session ends while she is a copy here nobody is made her owner, so `Table::EndSession` keeps her for the same two calls (`KeepAlone` forgets her when her body goes or a load starts; it does not run in the frames right after a leave, so `Step` also checks her name before each call). A new session that lists her as ours before the calls are done takes them over.
  Test: `tests/lichii/brain_state_test.cpp`, "boss-prebattle-0153".
- **Her look-up start in every game (fix-gohma-start-0144):** her fight starts when a Link looks up at her on the ceiling, from anywhere in the room. Her brain perceives only the Link of the game it runs in, and a copy's own asks are skipped at the wrap, so before this only her owner's look started it (row 303 claimed her only for a Link right under her, 4 m across). Now a boss copy's own AI asking another brain verb than the owner's, or starting another move, is told (`Table::TakeOwnFinds`), and while the owner's copy still waits on the ceiling (`WaitsOnCeilingForLink`) the Sync flags her targeting for 3 s (`Sync::NoteOwnFind`, `kCeilingFindKeepUs`). The server's row-303 rule gives her to that player (`chased_by`, never an unready game), whose game plays her find and intro; every other game's copy follows its verbs. Log: `bosses: Enemy_DungeonBoss_Gohma: our game's own AI found our Link while its owner's waits on the ceiling: claimed for our game, its fight starts here (fix-gohma-start-0144)`.
- **Her drop is owed to the fight (fix-gohma-no-drop-0152, replaces the one-starter claim):** `Dm_Deku_BossIn` is not the door's cutscene but her drop from the ceiling (`C01`..`C03`), the flow her Appear (`InsideTheDekuTree_BossAppear`) asks; the door's cutscene is the room's `InsideTheDekuTree_BossArea_ShutIn`. A game that joins another's start in her own room is never asked that flow by name, whoever owns her (`Director::Join`; fix-gohma-second-in-0152): its own door event plays it as its own part, and she stays in her wait with her owner. Asked by name on a copy, it waited behind that door event and ran a second time after it. Played on her own body, the flow ran the drop as a plain flow, asked by no boss and told to no copy (gohma-1d8-run2). Before her fight she moves only to a game whose Link she found (row 303; a copy whose own Appear is held keeps that find alive, `Book::TakeHeldAppears`); the starter no longer claims her (`Sync::SetStarter` is fed nothing). The Appear itself is owed: when she is ours, seen in her wait in this visit and out of it now, unhurt, and no Appear was taken in this fight, our game asks it through her own performer (`Director::AppearOwedOurs`, log `boss ask: ... (ours): out of her wait`), as after a hand-over in the middle of a find (gohma-1d8-run5); the ask gate marks it and each copy follows while she is unhurt, whatever animation it shows (`Director::AppearOwed`). "The fight has begun" is her Appear taken here, or lost life, never an animation (`CoopBoss::Readiness`). No game skips its door event at the starter's end (`Director::Skip`): skipped, it never set its flag, the room asked it again, and the copy was left in `Walk_Start` (gohma-4313-run3). After any event of ours, what a boss copy does is no find and no claim until it is back in its owner's wait, at most 10 s (`Sync::kEventLeftoverUs`). Whether her drop was played is read from her owner's animation in every game (`Director::NoteOwnerShows`): a player who came back in the middle of her fight and becomes her owner does not ask it again. A copy's Appear that passed with no owner's ask counts as the ask once she is made ours within 10 s (`Book::Publish`).
- **No split shot (from the game's files):** Queen Gohma has no spit or other shot. Her pack's `ActorHolderParam` holds one made actor, `Enemy_DungeonBoss_Gohma_Egg` (her eggs, made by `DungeonBossGohma.action.spawn` through `OneShotActorHolderTryRequestCreateActor`, from the boss owner only, #178), and no `*_Bullet_*` actor of the game is hers. Her attacks are the claw (`action.basicattack`) and the jump off the ceiling, both on her own body.

### King Dodongo (Dodongo's Cavern, child)
- **Inhale / fire breath:** aimed at one player; any player can throw the bomb in. **Roll:** chases one player.
- Fun with turns: yes (whoever he faces is the bait, another bombs him). **Change:** turn after **every** roll and
  every breath (turn length = every attack), so nobody waits a whole minute.
- **Second breath (2 or more players in the fight; built, not run in a game).** `enemies/extra/001-king-dodongo.json`:
  his `BasicAttack` (inhale, then fire) becomes two of them with 6 frames between and 60 frames after. The second
  inhale is a second open mouth for a bomb; a bomb he eats in either one stuns him as before and ends the move. The
  second inhale also calls his babies: his breath skips them only right after a roll that called them, and the first
  breath ends that. The chain sits on `Run`, an action his land battle graph never asks for; with one player `BasicAttack` is his own node.
  Each game reads its own count, so a downed player's screen may show one breath only. One breath as before with the
  option "Multiplayer fights" off, in race mode and in a Trial of Courage. Only a randomizer seed built with the kit's
  extra enemy files has it, and the kit gives those only once `OOTRR.txt` says `extra_behaviors=1`
  ([README](../enemies/extra/README.md)).

### Barinade (Jabu-Jabu, child)
- **Tentacles (3), jellyfish ring, body:** the beam is aimed at one player.
- **Change:** part targets for the tentacles' zaps (each player cuts one); the jellyfish ring spins toward its
  target, so turns every attack. Not tested yet (no save with Barinade's room before his fight).

### Group hits and the limit per down (boss-group-hits)
Only with the host's **Multiplayer fights** option on and another player up near the boss. Alone, co-op idle or the option
off: the game's own fight. Not proven in game yet.
- **What one down may take** (`coop_boss_down.h`). Life / most a down takes / downs: Phantom Ganon 42 / 14 / 3,
  Ganondorf 70 / 14 / 5, Gohma 21 / 7 / 3, King Dodongo 24 / 8 / 3, Barinade 15 / 4 / 4, Volvagia 60 / 12 / 5, Morpha
  48 / 10 / 5, Bongo Bongo 56 / 14 / 4, Twinrova 48 / 14 / 4, Ganon 36 / 14 / 3, his second half 18 / 6 / 3. A down
  that starts at its share or less is the last one and may kill. No final volley decides it (the volley stays off).
  A hit outside a down is the game's own, and a boss whose down is not read has no limit. The owner's game applies it in
  its Life step, to every hit alike; the hit keeps its sum, so the boss flinches. Koume and Kotake have no limit.
- **Half of the group hits** (`coop_boss_group.h`). At every opening half of the players up in the room (rounded up)
  must hit the boss, at the last one everyone: Gohma, Barinade, Volvagia, Morpha, Bongo Bongo, Ganon (any hit while he
  is down), King Dodongo (the bomb he ate; one that ends within 8 m of him counts for its thrower) and Ganondorf (any
  hit from 0.5 s after he went down), Phantom Ganon (the same: the ball sent back does not count, the sword in his down
  does) and the fused Twinrova (any hit while she is down, and the blast that made her fall). Too few: the next down
  is the same opening again, the hits stay counted, and at the last opening the boss stays at 1 life at least.
  Ganondorf's and Ganon's last opening is all in one down: one miss and all go again; the first Ganon has no last
  opening. The banner says "King Dodongo: 1/2".
- **Who counts as in the fight** (`CoopBossDown::UpNear`, every boss): whoever is up within the boss's area by the place
  they send; the body they have here counts only while no place of theirs is known. Downed, away and Villain players do
  not count. Who can be *aimed at* is a smaller list (not within 3 m of our own Link, for one): never count with it.
  A player who left still counts for up to 5 s (`kSceneStaleUs`).
- **Who is waited for:** players who are up in the room when the down begins. Down, gone or kicked: not waited for, so
  no boss can become unkillable that way. There is no idle rule: the host kicks. But an opening that came again three
  times with too few waits for nobody any more, so one player's missing hits never keep a boss alive for good: a
  standing host, or a guest's split-screen player, whose hits come as that guest's. The owner sends the count in
  component 52, so a new owner goes on with it. At the fused Twinrova the others are counted by the places they send,
  not by a body she could aim at: she is not steered, so a player whose shield is up has no such body. Not seen in a
  game yet for her or Phantom Ganon.
- **Koume and Kotake** (`coop_boss_sisters_hold.h`): no sister falls before half of the players up (rounded up) have
  each sent a beam back; until then she keeps 1 life and goes on attacking, and the server hands her on after each
  attack to a player who has not done it (`group_wait`). After the first falls the count starts again for the other.
  Six beams in a row with nobody new end the wait here too.

### Phantom Ganon (Forest Temple, adult)
- **Stage 1, paintings:** he rides out of a painting toward his target; the others can shoot him. With turns each
  player gets a ride at them. Fun: yes.
- **Stage 1, the leap:** he leaps out of a painting and throws a bolt at the room's middle; four shockwaves run
  out from it in a cross. As copies flown on the owner's path the shockwaves hurt nobody but the owner. **Done
  (split shot):** every game makes its own bolt and its own four shockwaves, seen and felt in that game only, so
  each player dodges one cross, the same one, at the same moment.
- **Stage 2, the ball rally:** **one shared ball** (design-boss-rally-0151 P-A; it was a split shot, two balls at
  two Links): every copy's Shooter makes the owner's shot (one native ball per screen from the same call); a
  return goes to the owner, whose Ganon answers it (volley, knockdown), and comes back to every game as a reflect.
  Every ball goes to a random player in the room who is not down, the one who sent it back too (P-C).
  - **A return by a player who does not own him** (fix-phantom-ganon-rally-0152): his owner's ball waits at that
    player's figure for the return or the word that it ended there (fix-rally-ball-waits-for-player-0152; objects.md,
    "Boss rally balls"), then flies back to him and his own AI parries or falls. Without the wait it was over by the time
    that return arrived; for a word that still comes too late the rest of this point holds. The returned ball hits his copy in that player's game; that
    hit counts as theirs (`CoopBossRally::OurReturns`; the game names the ball or its maker as the attacker) and goes to
    his owner as a stun with its hit record. The owner's game plays that hit; if he does not fall in 0.6 s, his own
    knock-down move is asked of him (`CoopBossNative::Table::KnockDown`, verb 139), only when that player's return came in
    the last 6 s: another hit that takes no life (an arrow, the sword) never forces it. Not proven in game yet.
  - **The ball passes other players' bodies** (`CoopBossRally::BallPass`): whether it hits a player is judged in that
    player's own game. A body takes no contact only while a ball that was shot is within 6 m of it
    (fix-phantom-ball-wrong-player-0152). Held from the charge on, the game took that player out of his target slot at
    once and every ball flew at the boss owner's Link. While the ball flies, slot 0 is put back to the ball's player
    whenever no body is held and that player still fits (up, here, their copy not leaving), so his parry goes at them too.
    The ball's own player is not held at all while the ball waits before their figure (`BallWait::Spares`), and the next
    player goes in slot 0 only once the ball flies back (fix-ganondorf-ball-far-0153, Ganondorf the same): his parry
    (`action.parry.module`) is cancelled by the game when slot 0's target stands more than `ParryCancelAngle` (15 degrees,
    seen from him) off a ball that has flown out for more than 10 frames. Players side by side never saw it; with players
    apart the returned ball flew into him and stunned him.
  - **A rally ball that stays:** `coop: bosses: rally: ball <actor> (<name>) stays: state <s> for <ms> ms`, once for each
    ball and state after 10 s, in every game (orbs left after Ganondorf's charge attack; the cause is not known yet).
  - **A returned ball that is gone in the owner's game:** his knock-down move is asked in the owner's game alone, never
    sent to the copies (they played the fall while the owner's boss kept its move). The copies show his fall when the
    owner's game plays it. A ball still coming nearer to him is never counted as gone.
  - **The asked knock-down lands** (fix-phantom-return-stall-0152): his AI asks its slot's move again every frame, before
    our caller's turn, so the game answered our ask busy every time and he never fell. While the ask waits (30 frames at
    most) his AI's own asks of that slot are answered busy and kept from the game, and a busy answer of ours is asked
    again. While his fall plays **every** ask of his AI for another move is taken from it, a repeat too (fix-phantom-return-fall-r3-0152:
    the game's request function puts any other verb in the slot whatever its "changed" argument, so his AI's repeat of
    Fly replaced the taken knock-down after one frame, gpg-B 36073-36076; in the game's own hit reaction the ask carries
    the interrupt flag, `addr::kReqInterrupt`, and his action sequence is not run at all). His death, the game's own
    reaction and the knock-down's verb pass. At the fall's last animation (`KnockDownLastAnimation`) the move his AI asks
    starts over as ours.
    **His fall runs on** (fix-phantom-only-flies-r4-0152): the game runs a move's module only inside its request function,
    when the slot's own verb is asked again (main+0xc0f44 -> 0xc100c -> main+0xc2090); its own reaction node asks the
    reaction's verb every frame for that. Round 3 kept every ask away and asked nothing, so the fall stood at its first
    step: `DownTimeReaction_Start` only, 4.1 m above the floor, until the 900 frame limit (581b5f208, both owner roles).
    Now each ask of his AI for another move goes to the game as the knock-down's own repeat (`KnockFallRepeat`: verb
    139, changed 0, the taken ask's node), written over the request by the wrap. Asked with the game's interrupt flag
    from outside, the reaction would last one update only (main+0xcd570: no request for slot 0 inside the update ends it).
    The test verb 139 goes the same way. Not proven in game yet.
  - **A copy is shown** (fix-phantom-guest-invisible-0152, `Table::ShowStep`): for the same reason a copy's move runs one
    update when its own AI asks another verb (the owner's verb is put in once). His Appear shows him, and ends his
    no-hit bodies, only in its second update, and no move of the ball half does either: a guest could not see or hit him
    there. The owner's Appear is now asked on for a few frames on a copy, and a copy that is in the ball half (the
    owner's Fly, verb 7) and was not shown there yet runs his Appear once, then the owner's move again: after the phase
    change, for a late joiner, after an event and with a new owner. Log: `show: ...`. Not proven in game yet.
  - **A stunned boss opens for every player** (fix-boss-hits-one-player-0153, `Table::StunStep`, `StunOpenMs`): the same
    rule. King Dodongo, Volvagia and Bongo Bongo open their weak point in later steps of their stun's module (body masks,
    Bongo Bongo's eyebrow), so a copy whose own AI was not stunned stood at the first step: its player's sword struck the
    armour while the player who made the stun could hit. The owner's stun is now asked on there, once a frame, until
    shortly before that module's own chance time is over, then left as it is (open) until the owner's next move. The
    owner's game still judges every hit. Log: `the owner's stun (verb N) asked on M times in our copy`. Not proven in
    game yet; a copy that joins in the middle of a stun (after an event of its own) may still stay closed.
  - **A copy hides at the end of his ride in** (fix-phantom-ganon-paintings-0153, `HidesLate`, `Table::StunStep`): the same
    rule. His Disappear (verb 96) hides him and ends his hits 37 frames in, so a copy whose own AI asked another move stayed
    in sight and slid on to the next painting, where its player could not hurt him (the owner's was hidden). The owner's
    Disappear is now asked on for 1.4 s, and his 'Run' waits for it on a copy. Log: `hide: ...`. Not proven in game yet.
    A copy still on his horse after the paintings (reported once, cause not known) is said: `ride: the paintings are over`.
  - **The floor holds him in every game** (fix-phantom-owner-floor-0152, `FloorBodyDue`, `CoopBossGuard` `Want::floor`): his
    hurt move (134) turns off the contact of his controller's own body, and only that move's PhaseChange step turns it on
    again (his Appear leaves that body out). A copy never reached that step, so a game that took him over later let him
    fall through the floor in every fall. In the ball half's Fly the game's own request is now taken off that body, ours
    or a copy, by the game's own setter. Log: `guard: boss ... his controller body ... given back`. Not proven in game yet.
  - **A return after its ball ended asks no reflect** (fix-phantom-only-flies-r4-0152, `CoopBossShooterTable::Table::NotFlying`):
    the game's reflect request writes its asked state into any record, also one whose ball is asleep, and Phantom Ganon
    picks his attack only while his one ball is at rest (`PickConditionShootableRest`), else he only flies. A record
    read as asleep or only prepared is left alone in the owner's game and in a copy's; the return is still listed.
  - **A ball that hit the player is no return** (`CoopBossRally::ReturnCounts`): the hit list of a ball that is asleep
    may still hold that player's swing; said as a return, the owner asked a fall for a ball nobody sent back.
  - **A flight with no attack ends** (fix-phantom-return-stall-0152): his 'Fly' waits on the game's attack permission
    for his target. The stall check (row 149) judges that flight again although he travels and it is a wait (25 s:
    his AI chooses again, 3 times at most), and the aim keeper counts no change of place as an act of a flying boss
    (30 s: his target is put back whole with the game's SetTargetInfo, our Link first). Ganondorf's waits the same.
    Why the permission is lost is not proven (both times the game's own node had put a pack puppet in slot 0).
  - **His target goes down or leaves:** that player's copy is not deleted while he aims at it (0.5 s at most): he goes at
    another player first (`coop_aim_leave.h`, every steered boss). Before, he aimed at nobody and never attacked again.
  - **A ball's hit on another player's copy** is not said to that player: their own game's ball hits them.
- **Stage 2, the final volley (asked for; off since fix-phantom-ganon-rally-0152, `LICHII_COOP_BOSS_FINAL_VOLLEY=1`
  turns it on):** when he is almost dead, the volley goes to **every player in the room who
  is not down**, and he goes down only when all of them have sent theirs back. Every volley before it is one ball at
  random players.
  - **Which volley:** "almost dead" is a quarter of his full life or less (`kFinalLifePart`; the damage of his down
    state is not known). If he lives through it, the next volley is a final one too.
  - **How he is held:** his own knockdown is not touched. He goes down only when a returned ball reaches him, so his
    owner's game counts each return and, while another player who is up has not sent one back, ends that ball with the
    game's sleep before it reaches him (`Rally::Hold`), on every screen. The last missing player's return goes through,
    and the game's own rally decides from there (it may still parry that one).
  - **One ball after another**, not one for each player at the same moment: each next ball goes at a random player who
    has not sent one back, his owner's own Link last (that game sends its own Link's ball back at once, before our code
    sees it). A ball for everyone at once needs a look at whether his Shooter and AI take several.
  - **Who is waited for:** the players in the room who are up, by the place they send (`WaitedFor`), so also one close
    beside our own Link, whom no ball can go at just then. Down: not waited for from that frame. Gone or
    disconnected: within 5 s. Up again, they count again. A miss keeps the count, his down state clears it, a new owner goes on with it
    (component 44 `rally_done`). Alone: nothing is held.
  - **Heroes vs Villains:** a Villain is never waited for and never a ball's target, also when the Villain's game owns
    him. When no Hero is up there, his own AI picks.
  - **If the game refuses to end a held ball:** it is asked again for up to 2 s; still refused, that return is not
    counted, so the player is waited for again.
  - **Never forever:** 45 s after the last new player sent one back (`kWaitForOthersMs`), nobody is waited for any more
    (a player who stands idle, far off or never hits a ball): the next return reaches him.
  - Not proven in game: what his AI does after a ball that ends before it reaches him.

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
- **Change (Multiplayer fights on, two or more players; not yet seen in a game):** now and then small hands come at
  different players. By the players standing in his room now, those down, out or gone not counted
  (`lichii/hook/coop_bongo_hands.h`; one left standing: none):

  | Players | New hands a wave | Most alive |
  |---|---|---|
  | 2 | 1 | 1 |
  | 4 | 2 | 3 |
  | 8 | 4 | 5 |
  | 16 | 8 | 8 |

  A wave is one hand per two players, rounded up; the most alive is a straight line between the rows. The first wave
  comes 20 s into the fight, the next 30 s after the last; none while his eye is open (his row `IsWeakpointEnable`), nor in the 5 s after. A hand is
  the game's own `Enemy_Floormaster_Little` (life 2), made by the spawn director in the game that runs him (key bit 52
  under a rogue key) about 5 m from its player, always on the drum's skin (within 8.5 m of its middle, x -138.3 z 22; a
  player stands safely to 9.4 m), and shared as an ordinary enemy (`Sync::ShareFight`), so the game of the
  player nearest to it runs it. It has no Floormaster, so there is nothing for it to grow back into. The game takes no
  hit on a hand that holds a player: here a friend's hit goes through, and a hold of 4 s ends the same way. When he dies
  or is gone, each game takes off the hands it runs. Difficulty makes no copies in a boss room. Test:
  `tests/lichii/bongo_hands_test.cpp`.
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
- **Stage 2, Twinrova:** one body, one target: turns every attack. Her shots: each game's own bullet flies at its own
  Link, so every living player has one to catch (played by its author in two games, 2026-12-27; `docs/dungeons-boss.md`). Later: a charged Mirror Shield blast from any
  player stuns her for all (stun for all).
- **Row 222 (sisters held in an attack, the fight never ends; reports/twinrova-222-2.md):** each game's
  `Enemy_KotakeKoumeBattleManager` chooses the sisters' battle state from its own Link, and only their brain and
  action verbs are synced. Option C (enemies-01110, the safety net): the manager is flagged
  `object_presence::battle_manager` and the server moves its group only from an unfit owner (paused, dead,
  loading, gone) or an unready one, never by distance, a nearer player, a chase or a stun hit, so a new owner's
  manager no longer takes over mid-fight on a state it never knew. Option A (one manager decides for every game,
  its orders carried through the game's own message path) is its own branch, twinrova-a-01110.

### Ganondorf (Ganon's Tower)
- **Energy ball rally, multi-ball, light arrows:** the same as Phantom Ganon's stage 2 (asked for): one shared ball
  (design-boss-rally-0151 P-A: `IsRallyBall` names are never split; his other `Ganondorf_Bullet_*` shots stay split) that goes to a random player in the room who is not down each time (P-C), with the same final volley to every
  player when he is almost dead; a light arrow from any player stuns him for all.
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
- **Closed tail (Multiplayer fights on, another player up near him; not yet seen in a game):** stage 1 only
  (`coop_boss_tail.h`, every number in its `Numbers`). The game itself lets the tail take every hit at any time in stage 1.
  With the change it is closed until his light-arrow down: a hit on it takes nothing (blades, arrows, bombs, hammer) and
  a blade bounces off, by the game's own guard type on his Life (the one a shield gives: recoil, spark, clang), in the
  hitter's own game. The same word makes him start a guard move over and over, which cut his attacks, so that one move
  is left out while the tail is closed. The down opens it for 7 s or its share of his life (6 to 9, `coop_ganon_raid.h`), whichever is first; then it closes and his owner's game asks
  one jump attack of his, which also gets him up if he still lies. The game itself keeps him down for 6 s without a hit but
  only 2.2 s after the first one (up to 4.3 s), so in a group fight those times are written as 7 s into his own parameters, in
  every game, and put back after it (`coop_ganon_down_time.h`; log `coop: ganon: a light arrow lays him down for`). 60 s without an opening: it opens by itself once for the same 7 s, so no light
  arrows is no dead end. A game that came in later counts those 60 s from another moment than his owner: its tail opens too
  with the first life he loses there, and whoever owns him next goes on with its own count. The lock-on point on the tail (`Tail_Attention`) is there only while it is open, by the game's
  own valid switch. Every game works open or closed out from his animation and life; what a hit takes is the owner's
  answer. Alone, everyone else down, or the option off: the game's own tail. His hands and third eye are weak points in
  stage 2 only and do nothing for the tail; in stage 2 the game itself keeps the tail shut until the end.
  While closed, a blade also bounces off his legs and body, which take no damage in stage 1 anyway.
  Log: `coop: boss tail:`. Test: `tests/lichii/boss_tail_test.cpp`.
- **Light arrows of several players (Multiplayer fights on, another player up; stage 1; not yet seen in a game):** his down
  takes a light arrow of half the players who are up, rounded up, at least 2, each from another player
  (`coop_ganon_arrows.h`). They stay counted until he goes down, also past a new wave or a tail opened by its own clock. While
  a helper of his lives, and for 2 s after the last one, an arrow does nothing. Every game switches the light shock off on its
  own body of him, by the bit his AI has for it (`coop_ganon_shock.h`), so one arrow alone lays him down in none of them; the
  last one lets it in and his owner's game starts it. The owner counts: its own player's arrows as they hit, the others' by the
  stun they say to it (`DAMAGE` 0, cause light arrow). Who has hit goes with the owner's values as one more keyed value
  (`Squadala_GanonLightArrows`; no new message), so a new owner goes on with it. Notices on the game's banner: "Light Arrow 1
  of 2" for all, and to the player whose arrow did nothing "Ganon is protected: beat his helpers" or "another player must hit
  him". A game says a stun to the owner at most once in 2 s, so an arrow within 2 s of a refused one of the same player is
  not counted. Alone or with the option off: one arrow, as in the game. Log: `coop: ganon: light arrows are counted now`,
  `ganon: P2's light arrow: counted (1 of 2)`. Test: `tests/lichii/ganon_arrows_test.cpp`.
- **Stage 2 (sword lost):** same. His second half is a body of its own (`Enemy_DungeonBoss_Ganon_SecondHalfBattle`).
- **Arms and third eye are broken for everyone (`coop_ganon_parts.h`; not yet seen in a game):** the game takes a hit off an
  arm's life only as the hit is made, so each game counts its own player's hits. An arm (or the eye) that breaks in one
  player's game is said to his owner as a stun is (DAMAGE 0, its hit record names the part), each second until it is
  broken there; the owner's game breaks it, and its lives and `CurrentSequenceType` go to every copy. Those rows go one
  way only (`kOneWayRows` in `coop_brain_state.h`): lives fall, the sequence rises. So the owner's phase brings everyone
  on, a copy that is ahead is never put back into the arm phase, and a late joiner or a new owner takes the state over.
  A life of 0 alone is no break (`PartsMemory`): a copy claims a part only after it has read it whole on that body, and an
  owner sends a 0 only for a part it has read whole or that another game broke; such an arm stays broken when its own Enter
  fills it later. An owner whose sequence or arms are back for 60 frames is in a new fight: the copies go back with it.
  Two players' hits on one arm add up (next point).
  Log: `his left arm broke here, said to P1`, `broke in P2's game: broken here too, for everyone`.
- **His arms in a group (`coop_ganon_arms.h`; not yet seen in a game):** what a copy's own player takes off an arm is said to
  his owner at the next walk (DAMAGE 0, `CoopGanonParts::CutRecord` in its hit record: the arm, the loss, how often it had
  healed), so **everybody's hits on an arm count together**. With Multiplayer fights off they do not: a copy's hits are its
  own game's, only a broken arm is broken for everyone (`Table::SetArmsTogether`). With them on and two players
  up: each arm has 200% of the game's 12 life with 2 players, 330% with 4, 550% with 8, 900% with 16
  (`CoopGanonRaid::kArmPct`), and **both are to be broken within 20 s of each other**: else the first one heals to half of its
  life. The game itself writes its 12 into both arms as the arm phase begins, which comes after our raise (his intro still
  runs then): that fall is no hit (a copy does not say it), and his owner's game puts back what the arms had (log: `the game
  filled both arms anew as his arm phase began: put back to`). The banner says "Left arm broken! Break the other one!", and when it heals "His left arm healed! Break both arms
  together!". The broken and the healed look are the game's own: his AI works both out of the arm's life each frame.
  Only his owner heals (0.5 s later, for a hit still on its way); every game keeps the time, so a new owner goes on with it.
  The other arm broken by another player in the 30 frames after a healing: both count as broken. While only one player is up
  nothing heals; once another is back the 20 s start again. Healing goes the way of the eye's (`Table::Heal`, `kHealedKey`).
  Log: `coop: ganon: arms: his left arm broke first`, `his arms at 200% of the game's life`, `P2's hits took 4 off his left
  arm: 8 left`. Test: `tests/lichii/ganon_arms_test.cpp`, `brain_state_test.cpp`, `objects_test.cpp`.
- **The sword moment (`coop_ganon_sword.h`; not yet seen in a game):** with Multiplayer fights on and two players there, as
  both arms are broken every Link loses the Master Sword from the hand and the Stalfos of stage 2 come at once. His AI has a
  step of its own here ("endure", `CurrentSequenceType` 1, 300 frames by `ForceSeqProgressCounter` on his board): every game
  holds that float high until the wave is beaten (none alive for 3 s), then puts its old value back and he goes on. It is over
  after 75 s anyway, after 20 s when no Stalfos came, and at once when one player is left, he is gone or the option goes off.
  If he still endures 15 s later his owner's game puts him on to the next phase (log: `he still endured`).
  The sword never leaves the pouch. What goes is the flag `PlayerStatus.EquipWeapon` and the piece on the body, by the game's own
  call for it (`kRemovePiece`); it comes back by the flag and the game's own equip, also after a lost session. It is given
  back only in the same try and only while it is in the pouch (`PouchData.Weapon_Sword_Master.StockNum`). Every load of a
  save, Game Over's Try Again too, ends the moment and forgets what was taken (`CoopSave::SaveLoadStarts`). A save made
  during it holds an empty sword hand, so after a load the hand is looked at once: an adult Link, the flag empty and the
  sword in the pouch: the sword is put in the hand, unless his first body stands (there the game has taken it, and a
  guest's load writes the group's pouch count back). In a session always (it may be another player's save); alone only on a
  PC where it was taken once (`coop-ganon-sword.txt` beside `coop.ini`). Biggoron's Sword
  stays in the hand. The Master Sword taken up from the menu meanwhile goes again; another sword taken up then stays until
  the end, when the Master Sword comes back. Nothing is sent: every game
  sees his step and the helpers and reckons alike. The banner says "Ganon knocked the Master Sword out of your hand! Beat his
  Stalfos to get it back!" and "The Master Sword is back in your hand!". Alone: nothing of it. Log: `coop: ganon: sword:`.
  Not known before a game run: whether that call takes the sheath along, and how the empty hand looks to the others.
- Log only: our own first-half Ganon with two or more players up or down there and no attack for 10 s says so
  (`coop: ganon: first half, ours: no attack for ...`): what he plays, at whom he goes, and his tail's state.
- Who he goes at, both stages: "Ganon's target" below.
- **Attacks faster (Multiplayer fights on; not yet seen in a game):** with two or more players there (an open fight: a game
  that loads first is alone until the next is in, up to his first lost life) his attack animations play at 120 / 125 / 130% with
  2 / 3 / 4 or more players in his fight, and 10 points faster in his last stage, his rage (`GanonSpeedPct`: 130 / 135 / 140%), never more (`kGanonSteps`, `kGanonMostSpeed`, `kGanonMostRage` in `coop_boss_pieces.h`: the one
  table to tune). Only the rate in the game's own play request is changed as an attack starts (main+0x2022a0 and
  main+0xace1b0, +0x14; `IsGanonAttack` has the names), in both stages; an attack already running keeps its rate. A copy
  plays its owner's rate. Stuns, falls, downs, turns, walking, running and the middle scene keep the game's speed, and
  so do `JumpAttack_Start` and `_Loop`: his AI sets the jump's speed by the frames left, so he would land short (his
  landing plays faster). His hits do not grow with the speed; they have their own step, next. The count is the server's at his first lost life (as his life), before it the one the changes
  came on with; players who leave or come later change nothing.
- **Hits harder (Multiplayer fights on; not yet seen in a game):** what his two bodies and his shots
  (`Ganon_Bullet_*`, `DungeonBossGanon_Bullet_*`) take from a player is 125 / 140 / 150% with 2 / 3 / 4 or more players
  (`kGanonSteps`, the same table and count), on top of the difficulty's boss damage (a shot: enemy damage), never over
  400% in all. His bodies in all with 2 / 3 / 4 / 6 players: Normal 131 / 154 / 172 / 187%, Hard 196 / 231 / 258 / 280%.
  With the host's "Scale with players" off: 125% for any group. A hit counts once: in the hit player's own game
  (`Kinds::Step`), or, when the owner's Ganon hits a player's copy, in the owner's game before the hit is sent
  (`coop_boss_game.cpp`; the hit player's game scales nothing there). Life goes in quarter hearts and the parts are kept
  for the next hit: at 125% a first hit of 1 to 3 quarters costs no more, 4 costs 5, 8 costs 10, 16 costs 20, and four
  hits of 1 cost 5. The boss rings keep their own quarters.
- **More hits with more players (Multiplayer fights on; not yet seen in a game):** his life counts for more with every player
  (`coop_ganon_raid.h`, a row for each count; the count and the switch are his attack speed's), on top of the difficulty's
  boss life, which grows with the players too. In all, on Normal:

  | Players | 2 | 3 | 4 | 8 | 16 |
  |---|---|---|---|---|---|
  | Stage 1 (36 life) | 265% | 360% | 425% | 780% | 1600% |
  | Last stage (18 life) | 400% | 540% | 640% | 1040% | 1600% |

  One opening of his tail takes at most 9 of his 36 life with 2 to 4 players, 8 with 5 to 8, 6 with more: at least 4, 5 or
  6 downs, and more for a group that does not take that much in the 7 s. With the host's "Scale with players" off: the row
  of two players for any group. The shown life follows it (`Kinds::PctFor`). His arms and his third eye have lives of their
  own, which this does not change. Solo or the option off: the game's own. Log: `coop: ganon: his life counts as`.
- **Last stage: three downs (Multiplayer fights on, another player up; not yet seen in a game):** in the game his broken third
  eye lays him down until he dies: that action has no time that ends it. In a group fight one down takes 6 of his 18 life at
  most (`coop_boss_down.h`). After 7 s or those 6 his owner's game asks his jump attack, which gets him up; 2 s later his eye
  is whole again in every game (`coop_ganon_final.h`, `Table::Heal`), to be broken for the next down. How often a part was
  made whole goes with the owner's values as one more keyed value (`Squadala_GanonPartsHealed`; no new message): a part's
  life may rise in another game only with it. If he does not get up after three asks, that down may take all of his life, so
  the fight can always end. Another player up once in a down counts for all of it, as for the 6: the partner going down or
  leaving meanwhile changes nothing. Log: `coop: ganon: last stage:`. Not known before a game run: whether all his hit places and
  lock-on points are right again once he was got up.

### Ganon's helpers (multiplayer fights)

Helpers came in nine two-game runs, each time after his tail had opened by itself; the numbers by stage below, the first wave without a down and a wave after a light arrow's down are not seen in a game yet. With "Multiplayer fights" on and two or more players in Ganon's last fight, Stalfos, ReDeads and Fire Keese come to help him, for every player, the one he faces too. All numbers are in one place: `kTailTable`, `kArmsTable`, `kEyeTable` and `kNumbers` in `lichii/hook/coop_ganon_helpers.h`.

Each stage has its own (the numbers between are in the tables):

| Players | Stage 1 (tail): Fire Keese | Stage 2 (arms): Stalfos | Last stage (eye): Stalfos / ReDeads / Fire Keese |
|---|---|---|---|
| 2 | 6 | 3 | 2 / 1 / 4 |
| 4 | 9 | 4 | 3 / 2 / 6 |
| 8 | 14 | 8 | 6 / 3 / 10 |
| 16 | 22 | 14 | 12 / 4 / 10 |

- **When**: that many are the most alive too. Stage 1: a wave 10 s after the fight is open with two players and no movie (`first_ms`), or once a down before that is over, the next one 15 s after the last Keese of a wave is gone, for every group (`keese_gap_ms`); a wave is not filled up while one of it lives. Stage 2: 10 s after it begins, then every 70 s what is missing. Last stage, his rage: all three kinds as it begins, and again after each down he gets up from, and every 35 s what is missing (`rage_gap_ms`, half the time of stage 2). As both arms break the Stalfos come at once (the sword moment, above). A kind the new stage does not have goes and leaves nothing. One enemy at a time, 1.5 s apart (0.75 s from 8 players). None comes while he is down; a wave due then comes when he is up.
- **Where**: on ground a player has stood on in this fight, 8 m from every player and from him (5 m if there is no such place), not in a fire ring, ReDeads 6 m apart. Each comes with an effect of its own kind.
- **Pace** (not seen in a game yet): a Stalfos and a ReDead walk, jog and run at 120% of their own speeds, a Fire Keese flies at 120% (`walk_pct`; `MovementParam`, as Gohma's larvae; a Fire Keese's is the plain Keese's, so that changes too while the fight lasts). Dash speed and the time between waves are the game's own. Every game in the fight sets it and puts it back. The log says for each kind `helpers walk at 120%: <actor> set`, or that it has no `MovementParam`.
- **Attack speed** (not seen in a game yet): a Stalfos and a Fire Keese attack at 120% (`attack_pct`): the game that runs one asks for its attack animations at rate 1.2 (`HelperRate`, as Ganon's own attacks), so the hits come with the animation, and the copies play at the owner's rate. Not the Stalfos' jump through the air (`JumpAttack_St`, `_Lp`), which could land short. Their wait to the next attack is 83% of the game's own (`AttackInterval`), unless Ganon or a ReDead here shares it. A ReDead attacks and waits as in the game. The log says `helpers attack at 120%, wait 83%: <actor> ...` for each kind.
- **Life**: 8 for a Stalfos (18 in the game) and a ReDead (12), taken off through the game's own Life step. A Keese has 1.
- **Who they go at**: a Stalfos or Keese takes the player with the fewest helpers, any one on a tie, and keeps them until they are down or gone (`CoopBossAim::HelperShare`, `steady`). Each game shares out the helpers it runs. At most three Keese for each player who is up, and 1 s from the start of one Keese's dive at a player to the next one's: until then the ask for the dive is answered "slot busy" (`Dives`), a dive that runs is never cut. A player who is frozen (`FightStanceOf`), or at a ReDead that plays its attack (within 2.5 m: held), is spared while another one can be chosen (`CoopBossAim::SpareHelpless`); the Keese then stays with its new player. A ReDead takes whoever is near, as in the game.
- **The leash**: a Keese 12 m from everyone, or with nobody in reach for 8 s, is given a player anew; 10 s later it goes and leaves nothing. A Stalfos or ReDead that far off for 15 s, or a Stalfos that does not move for as long, goes and another one comes.
- **Drops**: one enemy of a wave may leave what the game rolls for it, the others leave nothing. One co-op takes away leaves nothing in any game: every game follows the same leash and end rules for the others' helpers too (`Helpers::Told`). It goes by a hit; one that is still there 2 s later did not take it (a ReDead that sits takes none) and loses its life through the game's own Life step. One told to go no longer keeps the light arrows off him.
- **The end**: when he dies, his fight ends, the option goes off or fewer than two players are left, each game takes off those it runs. When the session ends or the connection is lost with a Link still in the fight, that game takes off every helper it has (`GanonHelpersEnd`); one that was just being made then (under 1 s) may still come.
- **A game with no Ganon** (its Link is still in his intro, or came late) ends nobody's helpers: only one that has seen him in this fight knows its end (`Helpers::met_`). It lists them unready (`Sync::SetGanonHere`), so the server leaves them with an owner who is down rather than give them to it.
- **How it is shared**: the game that runs him makes them (key bit 51 under a rogue key, 26 slots of their own); they are ordinary shared enemies with the mark `kExtraBit` in their id, `kDropsBit` for the one that may leave something. No message of their own. Every game keeps the same clock by his downs and the helpers it sees, so a new owner goes on with it. The server lets one game have 32 made enemies alive outside a Trial for this (24 before).

Test: `tests/lichii/ganon_helpers_test.cpp`.

### Wolfos: howl and flank (multiplayer fights)

Not run in a game yet. With "Multiplayer fights" on, two or more players near and two or more living Wolfos (white ones too) run by one game, now and then one that is not attacking stops, turns to the player and howls. 1 s after the howl begins another one jumps to the player's far side. A hit on the howler, or any reaction of its own, before the jump calls it off. First after 6 s of the fight, then 20 s from the end of one to the next. It is at most one at a time, and no more damage, life or speed.

- **The moves are the game's own**: Provoke (80, `Wolfos.action.Provoke.module`: it stands up to 4 s, then plays `Intimidation`) and Jump (13, `Wolfos.action.Jump.module`: it lands at the ask's first place). They are put in where its AI asks for a fight move, in the wrap of the action request (main+0xc08f0), before the owner records the ask, so the copies play them the usual way. No message of its own. `CoopWolfosPack` (`lichii/hook/coop_wolfos_pack.{h,cpp}`).
- **The player** is the Link of the game that runs the pack: its AI chases that one.
- **The landing** is 2.5 m behind the player as seen from the howler, and only within 1.2 m of ground the player or a Wolfos has stood or walked on in this fight (its height steady for 0.6 s, so no place passed in the air), at the player's height, so nothing jumps into a pit. None there within 2 s: no jump.
- **On the other screens**: a plain enemy copy shows the owner's slot 0 animation only, about 0.1 s late, and its own play is refused (docs/objects.md), so the howl should come with the owner's, whatever wait the copy's own Provoke counts. To see in a game.

### A friend's hit frees you (multiplayer fights)

Not run in a game yet. With "Multiplayer fights" on and another player near, a friend's hit on the ReDead or Gibdo whose scream froze you, or on the ReDead, Gibdo or Dead Hand's hand that holds you, frees you, and none of them freezes or grabs you again for 5 s. Mashing the buttons works as ever.

- **It runs in the held player's game** (`CoopFriendFrees`, `lichii/hook/coop_friend_frees.{h,cpp}`): the Link is frozen there, and the enemy that grabs him is run there. No message of its own.
- **The scream**: our Link runs InterruptSleepParalysis (239). The one that screamed is the nearest ReDead or Gibdo within 8 m, one playing `Shout` first. A frozen Link hits nothing, so when it loses life a friend hit it (a bomb he laid before counts too: any life it loses does; with several ReDeads near, the wrong one may be taken for the screamer). Our Link's Wait is asked, by the way that ends a stun (`CoopPvpStunGame::Wake`), again every 150 ms while he is still frozen, and with it the game's own heal of his SleepParalysis condition (210 frames), which would else keep him in that reaction. For 5 s his own 239 is answered as taken.
- **The grab** (BasicAttack 112): the friend's hit goes in through the holder's invincibility if it has one, so its own reaction ends the grab. If it still grabs 250 ms later, its next ask becomes a Wait. For 5 s a new 112 is answered as a busy slot. All this also starts at one that runs its grab within 2.5 m and has not caught the player yet.
- **To see in a game**: whether a holder takes no hit while it holds, whether its AI asks 112 again while it runs it (only then does the Wait come), whether the Wait ends the freeze at once, and how the let-go looks.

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
| Phantom Ganon | light balls (stage 2) | shooter ball: every copy's Shooter makes the owner's shot; a return goes to the owner and comes back as a reflect call | coop_enemy_shots.cpp IsShooterBall, coop_boss_shooter_table.h, design-boss-rally-0151 P-A | one ball, same place on every screen | **not seen in a game** (the #150 report: "light orbs go at player 1" was before 0.11.9) |
| Volvagia | flight + fire breath | turn rule + perception; the breath is a lasting beam that follows the body | coop_enemy_shots.cpp:15-19 | the breath points where the owner's body points | - |
| Volvagia | falling rocks | each game's arena, at its own Link | "Volvagia's falling rocks" below (row 234) | rocks fall on every player | whether a copy's Volvagia switches its arena on: not checked in a game |
| Morpha | tentacle grab | every tentacle runs in her owner's game (boss_parts_follow_root); each goes at the target of its own search, never set by us (`KeepsOwnTarget`: a set is followed by its end); in the Spin (the grab) her body goes at the owner's Link (design-boss-darklink-morpha-0144 C1). B-GRAB: in the Spin her owner may pick a player who runs a tentacle (FilterGrab). `LICHII_COOP_BOSS_GRAB_ANY=0` turns it off | coop_boss_game.cpp Steer, coop_boss_aim.h KeepsOwnTarget / KeepsOurLink / FilterGrab | slams at the player each tentacle's own search found; in the Spin that player too: our Link is grabbed, a Spin at another player's copy most likely misses (the catch is somebody riding the tentacle; read, not seen in a game) | - |
| Bongo Bongo | punch, swipe, crush, clap, clench (both hands) | both hands run in the body's owner's game (boss_parts_follow_root) and, with boss_steer_all, go at the body's pick; the clench (the grab) and the clap go at the owner's Link | coop_boss_aim.h FollowsRoot, HandKeepsOurLink; "Bongo Bongo's hands" below | the punch, swipe and crush go at the picked player on every screen | not seen in a game; a guest is never clapped or grabbed; what the clap does to another player's copy is not known |
| Twinrova (sisters) | fire and ice beams | both sisters run in the fight owner's game (`boss_parts_follow_root`) and, with boss_steer_all, go at one player picked between beams ("Koume and Kotake" below); every game makes the beam (split) at the owner's prepared place (shooter table), along the owner's broom (`coop_boss_look.h`) | coop_objects_sync.cpp:451-462; coop_boss_shooter_table.h:12-16, 37 | each beam flies the same line on both screens and hits who stands on it | not seen in a game |
| Twinrova (fused) | fire, ice, mixed shots | turn rule (4 ends, 12 s) + perception; split, at the owner's place | boss_turns.hpp:33-34; coop_boss_shots.cpp:37 | she looks at the turn's player on both screens; each screen's bullet flies at its own Link (played by its author in two games, 2026-12-27; a catch is not checked) | - |
| Ganondorf | energy balls, multi-ball | light/charge balls shared (one ball, the owner's), other shots split | coop_enemy_shots.cpp IsSplitShot (IsRallyBall), design-boss-rally-0151 P-A | one ball; a non-owner's charge-ball return is P-C (IsReflect) | **not seen in a game** |
| Ganondorf | dash, slam, shockwaves | turn rule + perception; shocks split | coop_enemy_shots.cpp:58-61 | at the turn's player | - |
| Ganon | sword swings, tail | the owner's score of who stands up to him ("Ganon's target" below); no turns | coop_boss_aim.h (Aggro) | he faces the player who blocks in front of him | **not seen in a game** |
| Dead Hand | grab (hands), bite | the hands are plain enemies (the nearer player owns each); his body: turn rule + perception | "Mini-bosses" below (row 232) | a hand grabs the player near it | - |
| Dark Link | every move | **mirror per game** (design-150-darklink-mirror-0141): every game's copy runs its own AI, body, animation and place, so his Player* keys read THAT game's Link; the owner only judges his one life (held life, hits sent whole), his death releases every copy; no turns, a stun moves nothing. Phase 2: a copy whose Link is downed or an enemy form is held in its own slot 0 by the copy gate (`LICHII_COOP_DARKLINK_UNFIT_GATE=0`: only the log) | coop_boss_native.cpp (Entry::mirror, UnfitWatch in coop_boss_mirror.h); "Mini-bosses" below | each player fights their own Dark Link copying them, on one life bar; at the last hit every game's Dark Link dies on its own screen, then its doors open (B1: his room's clear is each game's own, `OWN_CLEARS`); a player still outside when another starts the fight can walk in and meets his own (the room lock waits at the door, docs/dungeon.md "Dark Link's room"); other players' Links swing at air on your screen. He picks his target by perception, once: while he is here every other player's puppet AND real Player copy is unseen to him (fix-darklink-nonowner-idle-0152, `Crawl::StepReals`), so he takes that game's Link; `boss aim: Enemy_MiddleBoss_DarkLink slot0=` says whom in every game | `LICHII_COOP_DARKLINK_MIRROR=0`: the owner's mirror on every screen |
| Big Octo | facing, spin, Shabom | turn rule + perception; Shaboms are owner-made minions | coop_objects_sync.cpp:465-466; "Mini-bosses" below | he turns to the turn's player | - |

No row keeps "always player 1". What is left of #150: attacks aimed at one player while others wait (Bongo Bongo's
clap and clench: the owner's Link only). Dark Link mirrors each game's own Link (row above). Barinade's beam is each game's own aim (row above).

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
reaches these stages only through the game's own rematch, which plays the boot event.

**No co-op trip into or out of a rematch stage (design-darklink-black-after-win-0144, 0.15.0).** The statue's flow
stores the player's pouch, lends the rematch's gear and gives the pouch back at the win or the way out. A co-op map
change skips that swap: into a stage, the win gives back a pouch never stored (no gear, 0 of 0 life and magic, a black
load); out of one, the player keeps the lent gear. So `CoopTeleport::LentGearScene` (the generated hall list,
`CoopKillGate::IsHall`, minus `EnemyMuseum`, which keeps the player's own gear) refuses, in `Trip::Accepted`, any
trip between such a stage and another scene, with a chat line; the same stage to the same stage stays a place move.
That one place covers `/teleport` and the Down but not out respawn beside a partner (refused: the respawn goes to the
entrance). The guest come-back (`PlanComeBack`) never plans a map change into one (`boss_stage`), and the Heroes vs
Villains place mover asks no map change while our Link stands in one. The play-test bridge's warp stays a test tool.
**A test warp never stores the pouch: the win there ends black.** Never judge a stage's end after a bare `warp`; enter
by the statue.

### The boss rush's end in co-op (build-rush-end-p1-0144)

**Each game ends its own rematch.** A boss rush stage asks its own end (its `EventRequestActor`) from what its boss
does in that game. In `DarkLinkStage` the end (`DreamBossStage_TimeCountStop_DarkLink`) needs two things in the same
game: Dark Link **Dead**, and the latch of his **IsBattle** (he was fought there; the same latch starts the rematch's
timer). The other boss rush stages with an end asker wait only for their enemies' Dead, which every copy gives by its
own death. Dark Link runs his own AI in each game (the mirror), so two co-op cases never ended there:
- **A partner downed when he died:** the unfit hold (`CopiesGatedIdle`, design-150 phase 2) kept his copy idle, so his
  death never played and gave no Dead. A copy whose death is on (its owner's death, its life 0, its death begun) is
  never held now: `coop: boss: Enemy_MiddleBoss_DarkLink: its death is on: not held (...)`.
- **A partner who never fought him:** no IsBattle in that game. `CoopRushEnd` (`coop_rush_end.h`, one row:
  DarkLinkStage) asks the end of our game alone (`Requester::WantOwn`) when our game had him, he died and his actor
  has been gone 2 s, and our game did not ask it itself: `coop: rush end: Dark Link is dead and our game did not ask
  for the end: asked`, then `... asked by us (taken)`. Once per stage load, again only if not taken, at most 3 times.
  Session only (solo and co-op idle never), with the boss cutscenes off too, never in a Trial run.
- The way out of a rematch stays the game's own: the museum's Navi talk, which gives the own pouch back.

### A Like Like's hold in co-op

- **Freeing a friend:** any player's hit on it lets its catch go, the game's own way. The game whose Link it holds says
  "held here" (`object_presence::grabbed_here`, as for a carried Cucco), so the server runs it in that game at once. This works with the
  Multiplayer fights off too.
- **It holds longer only while a friend is near (Multiplayer fights on; not yet seen in a game):** with two players who can act
  within 30 m of it (not downed, away or gone), `GachaInputFrame` on its own `Enemy_LikeLike.action.BasicAttack.module`
  board is 480 frames (8 s) instead of 330 (5.5 s). It lets go by itself then. The game reads the time as a hold
  starts, so a hold that has begun keeps its time when the friend leaves. Otherwise the game's own value
  (`coop_boss_pieces.h`; tests: `tests/lichii/boss_pieces_test.cpp`, `objects_test.cpp`).
- **The one caught always gets free:** that module ends a hold by this one timer or by its catch being off it, and the
  timer runs out sooner with each press (`GachaTimeSpeed` 24), so a longer time only takes more presses.
- **To check in the game:** the same data has `MaxRestraintFrame` (360, 6 s). That module does not read it, and what
  does is not known; if it ends a hold, the 8 seconds stop at 6.

## Whole-game survey (2026-11-21): every enemy, room event and push puzzle

Three surveys of the romfs (every map, actor pack and event flow) for places tonight's fixes apply. Applied without
a game run (unit tests only), for players to check:

| What | Where it went | Check in a game |
| --- | --- | --- |
| Never mid-attack: no enemy changes owner by a chase, the near rule or a nearer player while its owner's attack runs (a grab or hold stays on its victim), at most 8 s | server `attack_hold_max_us`, `mid_attack` | B hits a Like Like holding A: A freed, A moves after |
| Not applied (geno-fix-0119): boss-style turns for one-on-one fighters (Iron Knuckles, Poe sisters Amy/Beth/Joelle, Stalfos, Lizalfos, Dinolfos, white Wolfos, the club Moblin). Their AI is a plain enemy's (it chases only its owner's Link), so boss rules would pass them between players: the mob shuttle the owner settled off. They are not bosses: the kinds in the list above take the plain-enemy turns, with caps | none: they are plain enemies | no "boss turns:" lines for them; "enemy turns" for the listed kinds |
| Packs under one owner: Lizalfos/Dinolfos, Stalfos, Wolfos and Iron Knuckles (fix-ironknuckle-sit-0144: the Ganon's Castle throne pair stands up from its Reference partner's life, read in its own game) of one family within 25 m are one group (root: the lowest id), so their teamwork (messages between their AIs: `IsRequestingCoop`, `IsDisableMeleeBattle`...) runs whole in one game (never the boss bit: plain enemies, no turns; geno-fix-0119) | `PackFamily` in `GroupsOf` | one owner for both of a pair; one attacks at a time |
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
- Meg's fight started again under living decoys (meg-wipe-0153): her LandBattle makes her decoys only when their
  holder is empty; started anew while they live, it waits in verb 40 for them to go. Only a hit, or the message her
  own disappear and her way home (brain verb 16) send, ends them. Two things of ours started it anew: the target
  steer (her AI dropped every slot 0 set from outside and searched again) and the re-choice after a take-over (12 set
  again). So nothing is set on her (`KeepsOwnTarget`: she goes at whom her own search finds), and her re-choice sets 16 in
  place of 12 (`RechooseVerb`) and, when she is still in 16 three seconds later, 12 (`home_until`; 12 finds a target
  by itself, 16 does not). The same when the session ends mid-fight, unless our game leaves the scene first.
  Read from two logs of one failed retry; seen in one two-game run (she fights again on both screens; a late partner was not tried).
- Meg and her decoys 500 m over the hall (fix-meg-height-0152): her own search took another player's real-Player copy
  while it was shown walking; it then stood still, their look donor stood in, and the copy was parked 500 m up. She and
  her decoys stand around her target, so the fight went up there. While a boss of ours holds a copy by its own
  search (`HoldsTargetBody`: Meg), that copy is hidden at its player's place instead (`FightHeld`), also beside our
  Link, and her hits on it go to that player's game as a steered boss's do.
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
| Lizalfos (Dodongo, a pair) | none | none | BasicAttackNotHitCount s32 /Once (BasicAttack[14]/[25], Jump[18], read InterruptRepelled). Pair: Lizalfos.action.CoopSwitch sends OneShotSendEnemyCoopWriteBlackboardBoolMessage ([4],[7],[38],[53]) that writes the PARTNER's IsReceivedCoopAttackMessage / IsReceivedCoopStandbyMessage (no writer in its own AI) | kill triggers DodongoCavern_Gimmick_DefeatLizalfos01/02 | kKeys: BasicAttackNotHitCount + the pair's 2 keys copied (IsReceivedCoopAttackMessage, IsReceivedCoopStandbyMessage, owner -> copy): one owner for both (`MiddleBossPair`, one group at any distance), so the call is written in the one game that runs both halves; a call not yet taken when the whole pair turns goes on in the new owner's game (design-boss-sync-complete "Lizalfos pair"; test brain_state_test "the Lizalfos pair's partner call pending at a whole-pair turn"). Not seen in a game yet |
| Meg (Forest) | Poe_Meg_Dummy (in PartRules, MinionMaker) | none | PoeSisters_ComboAttackNum s32 /Once (action.root[78], read InterruptRepelled); PoeMeg_IsCried /Once (action.root[38], read ReturnFromEventAI); PoeMeg_IsBattleDisabledUntilAppear (LandBattle actionseq[70], ReturnFromEventAI[0]/Once) | EventStartParameters empty; EventMiddleBossMegDummyRequestDeath; ForestTemple_SageOfForest_Appearance_Enemy_MiddleBoss_Poe_Meg | kKeys: PoeSisters_ComboAttackNum, PoeMeg_IsCried |
| Dead Hand (Shadow, Well) | none in his ActorHolder of parts; hands are plain enemies (row 232) | none | DeadHand_LandBattleBeginningLife s32 /Once (brain.landbattle[5], read interruptsmallhit); IsForceCancelSleepHoldActor /Once (escape[10], brain.hide[9]/[13]) | appear[18] OneShotSetGameDataBool; ShadowTemple_Level_Room_B1F_D_Defeat_DeadHand; BottomOfTheWell_08_Enemy_WipedOut (kill trigger) | kKeys: DeadHand_LandBattleBeginningLife |

Node-level check of the row candidates (COMMAND trees of the dump; the dump shows linked inputs but not constant
values, so "true/false" of a Set is not read, only where and when it runs):
- Kept (state a new owner cannot rebuild from place or anim): DarkLink IsPlayedBerserkStartAnim (/Once in GetAngry
  Update[76] and utility Root[7], beside IsBerserk); FlareDancer RideOffLife (/Once := QueryActorLife[26], snapshot) and
  IsAfterRideOffSetUp (InterruptDownDamage[31], fall[16], interruptstruggle Enter[8], utility[32]: phase flag); GerudoThief
  IsRequestSpinAttack (utility Root[5] /Once at start; LandBattle[28] /Once deep under SelectorGameBalanceAttackPermission:
  an attack choice); IronKnuckle HasArmor (InterruptSmallHit[10] on a hit: armor state); Lizalfos BasicAttackNotHitCount
  (BasicAttack Leave[14]/[25] hit or miss, Jump Enter[18]: counter) and the
  pair's IsReceivedCoopAttackMessage / IsReceivedCoopStandbyMessage (written by the partner's CoopSwitch one-shot: a call pending); Meg PoeMeg_IsCried (/Once in Cower[38]) and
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

## Boss target steer, phase 0 proof (design-boss-target-steer-0142, 2026-12-12)

Read only; nothing is set. The boss owner's game logs `coop: boss aim:` lines (`CoopBoss::AimFrame`,
its own caller in every session since A261, before that only once a `_Pvp` body had been seen;
`CoopBossWatch::AimWatch`, tests `tests/lichii/boss_watch_test.cpp`): once a second per boss it owns while another
player's body is in its scene, who Target slot 0 names (`ours`, `copy Pn` = player n's real-Player copy,
`puppet Pn` = their pack puppet or _Pvp donor, `other`, `none`) with the slot's raw words and that second's
changes / re-sets / hits; each hit of the boss on another player's body (`hit Pn's real-Player copy (sum s; ...)
(N2)`, from the game's Life step, patch 0007); at the fight's end one `end:` line with the totals.

| Not proven | Answer | How it was read |
|---|---|---|
| N1 where a slot holds its actor; which call sets one | **Found.** Slot n = `[[actor+0x270]+0x418] + 0x28 + n*0x130`. Kind u8 `+0x12a` (2 = an actor target), the game's ActorLink at `+0x08` (record `+0x10`, u32 generation `+0x18`, -1 none; the record names the actor at `+0x40` while its `+0x48` equals the generation), affiliation u8 `+0xdf`, FrameTimeSinceTargetSet f32 `+0x124`. Set calls: main+0x9dfe50 (slot, const slot* src; for a src of kind 2 it tail-calls main+0x9df6c0, the ActorLink copy) is what `OneShotTargetSetTargetInfoByPtr` runs; main+0x88eb10 (slot, perceive data, options) is what `OneShotTargetSetFromPerceptionID` runs (the AI's own pick of a seen emitter) | `dump/main.plain` with capstone: `QueryTargetGetTargetInfoActor` run main+0x2aee610 and its output binding main+0x59ce20; `OneShotTargetSetTargetInfoByPtr` run main+0x2953cf0; `OneShotTargetSetFromPerceptionID` run main+0x2952ca0. Constants: `CoopBossWatch::aim_addr`. The live check is the `kind= link=` words of the owner's line |
| N2 a boss attack's contact on a real-Player copy outside PvP | **Open: needs the owner's run.** The line `boss aim: <boss> hit Pn's real-Player copy` counts each hit record whose attacker is a boss we own on their copy's Life; none in a fight where slot 0 named `copy Pn` while the boss attacked = no contact | `AimContacts` (Life step) |
| N3 how often the game re-writes slot 0 | **Open: needs the owner's run.** `changes=` (its actor changed) and `sets=` (FrameTimeSinceTargetSet went back: a set, same actor or not) per second and in the end line | `AimWatch` |
| N4 attacks that read the target's Player state | Table below (node names; a C++ node may read more: the `coop: null read` line in the same fight shows it) | the bosses' AI dumps, coord `reports/build-boss-event-flag-0142-p0-tools/out` and `reports/bsc-miniboss-read-tools/out` |

N4 per boss (the AI nodes of the boss's own files that read a Player-only state of the target; "clean" = none by
name):

| Boss | Nodes | N4 |
|---|---|---|
| Gohma | none (only her event's `OneShotSetOwnAsInstrumentPlayer`) | clean |
| King Dodongo | `QueryPerceptionFilterConditionIsPlayerInteracted` in `PerceptionSetTargetBomb` (his bomb pick, not his target) | clean |
| Barinade | none | clean |
| Phantom Ganon | none by name; `PlayerOnlyBoss` today (held his phase 2 with a puppet, coop_dbno_game.cpp) | open |
| Volvagia | none (event only) | clean |
| Morpha | `QueryTargetIsSwim` (actionseq.root) | met by a land filter (C1 below): steered with boss_steer_all |
| Bongo Bongo | body: `QueryGetPlayerStatusIsActiveGlassTruth`; hands: `OneShotEnemyRequestPredationEatDamageToPlayer`, `QueryBongoBongoCatchPosition` (the grab), `QueryTargetIsAfterRevivalFairyInvincible` | hands: follow the body's pick, the clench and the clap keep the owner's Link ("Bongo Bongo's hands" below) |
| Kotake, Koume, their manager | `QueryKotakeKoumeGetBattleTargetMirrorShieldState`, `QueryIsTargetHaveActionVerbAttribute` 22 (the beam's target was hit) | met ("Koume and Kotake" below): steered with boss_steer_all |
| Twinrova (fused) | `QueryTargetGetTargetEquipedMirrorShieldAbsorbElement` (actionseq and utility) | open |
| Ganondorf | none by name; `PlayerOnlyBoss` today | open |
| Ganon | none by name | clean |
| Dead Hand (mini-boss) | hand: `OneShotEnemyRequestPredationEatDamageToPlayer`, `OneShotEnemyRequestRestraintSuperArmorEndToPlayer`, `QueryIsPlayerChild` | open |

A boss with an open N4 keeps its turn row and is not steered (design section 2).

**The small enemies of a fight** (larvae-targets, 2026-12-23; `CoopBossAim::kSharedHelpers`, `HelperShare`). Gohma's
larvae and King Dodongo's babies all run in the boss owner's game, and their own search keeps the first Link it sees, so
a whole brood went at one player. Their hits on another player's copy were dropped too (only bosses were listed). While
a boss of their group lives on the walk and another player's body is here, the owner's game shares them out: whoever hit
one has it for 4 s, else it keeps its player, else it takes the one with the fewest (the nearest of those); one helper a
frame moves over while two players differ by 2 or more, so a player who comes back gets a share. The pick goes into slot
0 through the same gate and the same target set as a boss's (`Refiller`: bosses first, one ask at a time), and the pick and the hits ride
the helper's own samples (`aim`, `aim_kinds`). No keeper, refill, fight place or watch line. Alone: the game's own choice.
Lines: `boss helper: <actor> goes at P<n>'s copy (its share, ...)`. Tests: `boss_aim_test.cpp` ("boss helpers"),
`objects_test.cpp` (larvae-targets).

First game run (NEXT2-193, 2026-12-23): the larvae were shared out with the players well apart; three faults, fixed in
larvae-targets-2, **not yet proven in a game**:

- *Whoever hit one was never followed.* The hits were stamped with the server's clock and asked for on our steady clock,
  so a hit was never "of the last 4 s". The aim board now runs on our steady clock only (`CoopEvery::NowUs`). This was so
  for every steered boss too: the "last hitter" rule works from now on, and a hit on another player's copy is no longer
  dropped (or kept too long) when the server's clock is ahead of (or behind) ours. A helper's hitter goes in at once
  (`Pick::close`): the wait of 4 s after a change is as long as the hit counts.
- *King Dodongo's babies got no share.* His fight's babies are `Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo`, which was
  not listed, and their reach 0 (any distance) was read as 0 m.
- *A helper that was hit kept its player through a whole bite.* The attack its samples send stays on after a reaction
  until its next attack is over (for boss turns). The share-out reads this frame's attack or reaction only
  (`Seen::own_attack`), so it can turn between two bites; what the samples send is unchanged.

Second game run (NEXT2-204, 2026-12-23): the share was right in the log, and the larvae still ran at the nearest player.
Their AI chooses again and again (`EnemyCommonTargetSearchAndSetModule`, update main+0x837f80 -> main+0x838170) and writes
its choice into slot 0 with main+0x88eb10, over what we had set; the gate then left the game's own choice alone for 4 s.
Now that write is answered (`lichii/hook/coop_target_hold.h`; Hookshot wrap 21, patches-v4 0102, so it needs a game built
with it): while slot 0 of a shared helper holds the player its share gives it, the choice of **another player** is not
run. All other slots, actors and targets (a bomb a baby eats) run as shipped. The hold ends in the frame the share moves
to another player, when the held player is down, away, a spirit or gone, when the helper is gone, when nobody else is
here, and by itself 0.5 s after the last share-out. `LICHII_COOP_TARGET_HOLD=0` turns it off. A hit by the player a helper
goes at already is told too (`Pick::hit_new`: `goes at ... (hit it, ...)`). Lines: `boss helper: the game's own choice of a
target is wrapped / is not wrapped`, `... the game's own choice of another player refused <n> times`. Tests:
`target_hold_test.cpp`, `boss_aim_test.cpp`, `module_test.cpp`. **Not yet proven in a game.**

The hold starts with our first Set, so in a game with the wrap the AI's own choice neither starts nor restarts the 4 s
wait of the gate for a helper (`TargetGate::Frame::held`): our pick goes in on the next frame outside its attack, and
again when the AI emptied the slot and chose someone else. Only our own changes stay 4 s apart. A slot that holds no
player (a baby's bomb) is left alone. In that run the same larva went from one player to the other and back: while a
player's own game is in an event or loads they may not be chosen, so their helpers go to the others, and one comes back
when they do. The line says why now: `goes at ... (its share: <why>, ...)`, and
`boss fighters: P<n> in / out: <cause>` tells each time a player may or may not be chosen any more.

Third game run (NEXT268, 2026-12-24): the wrap was asked 3202 times and refused nothing. main+0x88eb10's data holds at
+0xd0 not the actor but the game's perceived object (its id at +0x10, an ActorLink in it: record +0x210, generation
+0x218); the actor is read through that link now (`CoopTargetHold::ChosenActor`). The hold also covers a guest's copies of
the helpers, whose own AI chose over the owner's pick in the same way. In that run our own Link was no fighter in the
first frame after the game had stood still (its address is trusted for 1.5 s of wall clock), and its larva went to the
other player for good. What a walk saw of our Link (address, life, condition) and the hold itself are now stale only when
the game also went on for 30 presents without a new reading (`CoopFresh::Stamp`), so a hitch no longer drops them. The
`refused` line also counts the writes let through, and `boss fighters: our Link in / out: <cause>` is said too.
The places of the bosses' fights (FIGHT KEEP: another player's copy stays at their place through an action) had the same
clock, one second, and have the same rule now. The `boss fighters` line names the one condition that keeps a player out.

Fourth game run (NEXT304): the larvae still ran at the guest. About every second choice of the AI was let through. Read in
the search main+0x838170: (1) the AI empties the slot between two behaviours (the clear main+0x891ca0), and the hold
refused only while the slot held our player; (2) the search writes its outputs (x22: place, kind +0x0c, turn +0x10,
perceive data +0x18, "the same as before" +0x20) before the slot, so after a refused write they still named the guest;
(3) "the same" compares the slot's perceived id (+0xd0), which ActorLink::Set does not change. Now the choice is answered
(`CoopTargetHold::Table::Ask`): when the enemy perceives the player our share gives it (`[[actor+0x270]+0x330]+0x40`, one
list per sense), that player's perceive data goes into the game's own write and into the outputs, also for an empty slot.
Our own set is the game's whole one (`Refiller`, main+0x88efe0: link, id and perceived id +0xd0), so "the same" is right after it too. An enemy that does not perceive that player: refused as before while the slot
holds them, else let through. The line: `... answered with ours <n> times, refused <n> (...)`.
A small enemy keeps its player also when that player is within 3 m of our Link, in lift reach or in an action: with small
enemies in the fight their copy is then kept in place, hidden, instead of parked 500 m up (`FightKeepHelpers`); not while somebody carries them. For the
bosses such a player is still out (N1). **Not yet proven in a game.**
King Dodongo's babies had no `goes at` line in that run because the larvae before them had used up the first lines: each
kind of small enemy counts its own lines now, and one whose target slot does not read is told (`not shared out`).

**One bite hurts once** (larvae-targets; bosses and small enemies). The copy in the hurt player's own game can hit their
Link itself, and the owner's word of the same hit then comes inside the invincible frames of the first. The game refuses
it, and `GivePvp` wrote it to the life all the same (row 388, a rule for players' hits). A hit from `TakeOurs` is now
asked with `CoopPvp::Refused::drop`: a refused one is not written and its waiting replay is withdrawn. Players' hits are
written as before. Line: `the game did not take the hit of <q> ...; nothing written`. Tests: `pvp_test.cpp`.

| Small enemy | Target nodes of its AI | Shared out |
|---|---|---|
| `Enemy_Gohma_Larva` | place, direction, distance, validity | yes |
| `Enemy_BabyDodongo` | the same; `QueryPerceptionFilterConditionIsPlayerInteracted` is its bomb pick | yes |
| `Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo` | not read apart; in the run they dig out, run at a Link and bite | yes (no target slot: nothing is set) |
| Barinade's jellyfish and arms, `Enemy_Shabom_BigOctoChild` | none: no target slot in their AI | nothing to share |
| `Enemy_MiddleBoss_Poe_Meg_Dummy` | slot used to go round with Meg (`ExecutePoeMegFollowMoveTargetPos`) | no: they follow Meg |

Built (build-boss-aim-0144, phases 1-3): the steered bosses are `CoopBossAim::kSteeredBosses` (Gohma, King Dodongo,
Barinade, Volvagia, Ganon and his second half), each with a no-turn row (`TurnRule::steered`). In the owner's game
the policy picks, per boss and frame: while stunned the nearest; else whoever hit it within 4 s (a hitter keeps it 4 s,
then the newest other hitter has a turn, but not over a player who came close after that hit; the owner's own hits count too); else the nearest in 40 m, kept until another
is 2 m nearer. A boss with a ball rally takes its random pick before the hitter. The board's times are all our own
steady clock (fix-boss-aim-clock-mix-0153: before, a hit was stamped with the server's and never counted). The pick goes into slot 0 by the game's ActorLink::Set (main+0x2bc440),
only while the slot already holds an actor (kind 2), at most 4 sets a second. Hits on a real-Player copy go to that
player in the boss's samples (object component 35, `aim`), taken there by HurtOurLink; copies face the same pick.
Since fix-boss-target-t2-0151 the owner also sends each such hit's record kind words (component 42, `aim_kinds`), and
the hurt player's game takes the game's own hit of that kind (HurtOurLinkNative: its knockback, burn, freeze or
shock); a hit with no kind words, or with zero attack words, keeps the plain HurtOurLink. Lines: the owner's
`boss aim: our boss hit P<n>'s real-Player copy: sent as hit <seq> (<q> quarters, kind [<words>])`, the hurt
player's `... we take <q> quarters (HurtOurLinkNative)`.
`LICHII_COOP_BOSS_AIM=0` turns steering off. The guesses are logged once as `coop: boss aim guess:` lines.

**Every write of slot 0 is the game's own target set (fix-phantom-target-set-r7-0152).** The two older ways above and
below are replaced. ActorLink::Set on the slot's link left the slot's id (+0x00) and +0xd8 the old actor's: the game's
slot update (main+0x37b140) asks first that the link's actor has that id (main+0x37a9e0), and when not it only adds
the frame's time to +0xc8, so `IsTargetInfoUpToDate` (+0xc8 is 0) was false for good and Phantom Ganon's flight node,
which waits on it, never ended (lane gbc7-pgA: 5 min, 0 attacks, no ball needed). main+0x9dfe50 copies another slot's
info and is no set. Now Steer, the rally's next pick, its put back and the refill all ask the one Refiller: ActorLink::Set
on our block's link, then main+0x88efe0 (slot, that link, the game's options at main+0x4d414a0), which is what the
game's AI nodes and its own update call: clear, link, id, kind 2, +0xd8, the actor's side, one update with time 0.
One ask at a time (two frames); the first asker of a frame keeps its turn. King Dodongo's bomb slot (Target slot 5) has
a Refiller of its own, which keeps the copy main+0x9dfe50: his inhale only asks that slot which bomb it names.

Close and reassert (fix-boss-target-t1b-0151): a fit player (a candidate: in the area, not downed or away) within 3 m
of the boss (`kCloseM`) takes the pick at once while the current pick is farther than 3 m, before the attack hold, the
hitter and the hysteresis; the gate lets that new pick in mid-attack and within its 4 s dwell. Two players both close
keep the one picked. A close player and a last hitter farther off do not trade the pick every frame
(fix-boss-aim-close-player-0152, every steered boss): the later event has it. A hit takes it from a player already
close, until 4 s after the last hit; a player who comes close after the hit takes it (or keeps it, in a held attack) until the next hit. Close lasts
until past 5 m (3 m and the 2 m hysteresis). When the game's own perception writes another body over our pick in slot 0 (it puts our own
Link back), the gate sets our pick again on the next frame between attacks, at most once a second (`kReassertUs`; the
old put-back fought it 4 times a second). Lines: `boss aim: <boss>: the game wrote ... over our pick: <who> set again
(n this fight)`, and `reasserts=n` on the fight's end line. Tests: `boss_aim_test.cpp` (T1b). **Not proven in a
game:** that the boss keeps going at the close player after the re-set.

Ganon's target (fair-aggro, both halves; `CoopBossAim::Scored`, `Aggro`): he goes at the player who stands up to him, so
one can hold him while the others go for the tail. The owner's game keeps points per player: shield up and facing him,
in front of him (60 degrees to either side) within 6 m: 3; only in front that near: 2; a hit from the front: 1 on top,
not stacked; a hit from behind or being close: 0. Points fade to 0 over 6 s after the action stops. He changes target
only between attacks (and after the gate's 4 s), to a player with at least 2 points more; with nobody ahead he keeps his
target, then the nearest. This replaces the last-hitter and 3 m rules above for him; his stun rule stays. Left out while
another player fits: downed, away (paused, loading, cutscene, menu, dead), carried, frozen, shocked or asleep, our own
Link too. With one player who fits nothing changes. Nothing new is sent (the guard is component 12 of the player
sample); a new owner starts at 0. Line, at each attack's start: `boss aim: <boss> attacks <who> (points: ...)`. Tests:
`boss_aim_test.cpp` ("boss aim aggro"). **Not proven in a game**; the numbers are first guesses.

Refill (design-boss-twinrova-ganondorf-0144 phase G1, with `boss_steer_all`): a steered boss whose slot 0 held an actor
this fight and holds none for 3 s gets a player put back, again every 3 s while it lasts (never in an event or its
stun; judged by the slot, never by stillness), also with nobody else here. Our own Link first when it is up (its attack
permission is sure), else the policy's pick. The game's own call: main+0x88efe0 (slot, link, options), as
its node `OneShotTargetSetFromActor` runs it, with a link of ours (the game's malloc, once) bound by ActorLink::Set (two
calls, two frames) and options: with sight the game's
own constant (main+0x4d414a0: follow, sense 1), without sight (Morpha, an Iron Knuckle, a Lizalfos; A261) follow with
sense 0 (the system sense, which every perception has), with no perception follow unseen. It takes id, affiliation and
places from the actor and sets bit 0 of the slot's +0x12c; the game's tick of the slots (main+0xd4680) renews the places
(+0x20.., the AI's `LastUpdatedPos`) only with that bit, while the enemy senses the actor. The call used before
(main+0x9dfe50, a copy of another slot) left the places 0,0,0 and the bit clear, so a refilled enemy or boss named a
player and aimed at the map's origin (A261; read in the main dump, not yet seen fixed in a game). Line: `boss aim: <boss> refill: slot 0 holds no actor (kind n): <who> put
back`; the live proof is the next watch line's `kind=2` and an attack after it. N2's permission risk: a second idle at
the same copy with no act at it since the first keeps that copy out 60 s instead of 10 s (`idle at Pn twice`).

Plain enemies, slot 0 and the parked body (NEXT2-274, an Iron Knuckle hit by another player; not yet seen fixed in a
game). Slot 0 of an enemy of ours can name another player's real Player, which is parked 500 m up while their donor
shows an action: the enemy then waits for good. Read each frame for every enemy of ours while another player is here
(`Table::OurEnemies`; not the steered bosses, nor those of `kNotSteered`: the fused Twinrova, Dark Link, Dead Hand,
the Gerudo thieves): the players it names keep their real
Player in place as in a boss fight (`CoopPuppet::SetAimedPlayers`). Parked away all the same (within 3 m of our Link, a
cutscene, a carry), our Link is put in the slot after 3 s if he is within 20 m. And an enemy with an empty slot that
another player's hit wakes goes at the hitter (`CoopBossAim::WokenBy`): its own AI took the first body it perceived.
Line: `boss aim: <enemy> woken by Pn's hit, slot 0 names <who>: Pn put in it`.

Morpha (design-boss-darklink-morpha-0144 phase C1, in `kSteeredAllBosses`): her `QueryTargetIsSwim` picks her attack
from her target's swimming, so another player is a candidate only while their own game says they are on land (the
`InWater` bit of their sample's `as_move`; an older sender: on land); our own Link always is. Her tentacles
(`Enemy_DungeonBoss_Morpha_Tentacle`) keep the target of their own search (`KeepsOwnTarget`): a tentacle asks
for its own end when its target is not valid, and in a two-player run all 32 whose slot 0 changed while awake slept 5
to 8 frames later. Her attack (action verb 112) once did not end after that; that it waits on the lost tentacle is
inferred (fix-morpha-stuck-0153; the fix is not yet seen in a game). Still open: a tentacle searches only while slot 0 holds
nothing, so one whose own search took another player's copy still asks for its end when that copy goes away (the player
leaves, or the copy is made again), and she could stick again if the attack does wait on it. The steered mid-bosses'
AI (Big Octo, the Poes, Flare Dancer, Lizalfos, Nabooru's Iron Knuckle) was not read for the same check.
Her stop after a hand-over between two attacks (verb 24 for good) is her ride records: docs/dungeons-boss.md, "Morpha
stops for good after a hand-over between attacks".
Her other stop, action verb 116 (the rush at a swimmer): LandBattle's `SelectorMorphaBattleFeeling` takes `TargetSwim`
(verb 40 for 200 frames, then 116) while slot 0's target swims (`QueryTargetIsSwim`: attribute 14 of any of the
target's five current action verbs) or its last place is 0.5 m or more below her home. A player's copy that left the
water kept its swim: its own `PreAbyss` asks are answered as taken, which leaves the old verb running. Now such an ask
becomes the game's Wait while its player is out of the water (`CoopNativeGuard::CopyLeavesSwim`), and a copy the game
still reads as swimming is no candidate (`SwimsForTheGame`). That the copy held a swim verb is inferred (its height
rules the other input out; the verb was not logged); not yet seen in a game.
Two readings that help with other bosses: `QueryGenericMultiBool` mode 0 is OR, mode 1 AND (main+0x2a07560); and her
brain's own target search (`brain.root` [21]) runs only while slot 0 holds nothing or its target is not valid, so a
valid copy set there stays until something sets another. While her carried
`NowTentacleAttack` is 2, the Spin (the grab: the tentacle root's case 2, `MorphaTentacleSpin`, which acts on the real
Link), she goes at the owner's Link (`KeepsOurLink`). Her pick changes only between attacks: when
`NowTentacleAttack` / `NextTentacleAttack` change and 0.5 s
after (`AttackHold`; keys unchanged for 10 s: not held). Lines: `boss aim: Enemy_DungeonBoss_Morpha attack now ...`,
`... players in the water (bits ...)`, then `goes at P<n>` and the friend's `the owner's boss hit our real-Player
copy` line. **Not proven in a game:** that a slam on a friend's copy hurts that friend; the Spin value read from the
tentacle's AI (not from a run). Tests: `boss_aim_test.cpp` (boss aim C1).

Bongo Bongo's hands (2026-12-22, in `kSteeredAllBosses`): the server keeps both hands in the body's owner's game
(`boss_parts_follow_root`), where each hand's own search finds only the owner's Link. Steering only the body therefore
changed his pick and nothing else: every hand attack still went at his owner. Now each hand takes the body's pick
(`FollowsRoot`; Morpha's tentacles do not: they keep their own search's target). Two orders keep the owner's Link (`HandKeepsOurLink`), judged for each hand
by its own order (the body's carried `RightHandState` / `LeftHandState`):
- 9, the clench: the grab (`OneShotEnemyRequestPredationEatDamageToPlayer`).
- 3, the clap: it can seat the player in the hand too (`QueryRidableIsRidden`). What it does to another player's copy is
  not known. `LICHII_COOP_BONGO_CLAP_ANY=1` in the owner's game lets it follow the pick, for a test.

Nothing resets an order when its attack ends, so it counts only while the hand is not known to be between attacks. A
pick that changes in a hand's attack waits for that attack's end; the change to the owner's Link for a grab does not
wait, and between a part's attacks the 4 s dwell is not applied a second time (`PartPickAtOnce`). An order not read: the hand keeps its own search.

**Only players on the drum (bongo-poison-idle, 2026-12-22).** His selector attacks only while slot 0's target is on the
drum and starts its 5 s wait again in every frame it is not (dungeons-boss.md, "Bongo Bongo's on-stage check"). It looks
at slot 0's target, never at the owner's own Link. The pick had no such rule: it went back and forth between the owner in
the poison and a player on the drum, no 5 s ever passed, and he attacked nobody for about 80 s. Now, while a living
player is on the drum, only those on it are picked (`StageOf`, `FilterStage`; the game's own place test), the owner's
Link too, and a downed or dead Link counts as off. A target that leaves the drum is replaced at once, in an attack too
(`StageDrops`, `TargetGate::Frame::drop`); who climbs back can be picked again. The hands follow the same rule, in the
clench and the clap too, and so does the refill of an empty slot 0. With nobody on the drum, or solo, nothing changes.
Line: `boss aim: Enemy_DungeonBoss_BongoBongo: players on his stage (bits ...)`.

**One pick per attack (`PickTurns`).** His pause between two attacks is about 238 frames, as long as `kGateDwellUs` (4 s),
so a change that waited at the gate went into slot 0 just as the next attack started, and the attack ended in the same
moment (verb 112, then 40). His body sways, so two players who stand still traded the nearest place by more than 2 m. Now
the pick is made in the second after an attack ends (`kTurnUs`), changes at most once there, needs 4 m
(`kStageMarginM`), and then stays until the next attack ends. After that second the pick is the player slot 0 holds, so
the hands go at the same one. A player who leaves the drum still loses it at once, and one who comes within 3 m of his
body still takes it, in an attack too. When he waits 10 s (`kNoAttackUs`) without an attack of his own and another player
is on the drum, the held player is left out until his next attack and slot 0 goes to another at once: our place test is
read from his code, so a player at the edge can be on the drum for us and not for him. No
attack at that one for 10 s either: that one is out too. A stun, an event or any other move
does not count (only main verb 40 without the Attack and Interrupt attributes does). Line: `no attack in 10 s of waiting`.
**Not proven in a game:** that he keeps
attacking, that no attack breaks off any more, and what the clench and the clap do to the owner's Link in the poison when they close on another player's copy
(the grab's damage node names no target).

Lines: `boss aim: Enemy_DungeonBoss_BongoBongo_LeftHand order
<n>: goes at ...`. Still not steered, with their reasons in `kNotSteered`: the fused Twinrova (the target's
Mirror Shield), Dead Hand (his hands are plain enemies, each in its nearest
player's game), the Gerudo thieves and Dark Link (they read the player's own moves). **Not proven in a game.** Tests:
`boss_aim_test.cpp`.

Koume and Kotake (fix-twinrova-sisters-aim-guest-0152): both went only at the Link of the game that owns them. Now one
sister (Kotake, or Koume once Kotake is beaten) picks as every steered boss does: the nearest player who can fight, or who
last hit her. The other sister and their battle manager go at the same player.
- **No change in a beam.** While either sister attacks, all three keep their player. If that player goes down or leaves, the
  next one is picked at once but aimed at after the beam, on every screen: the other games are told whom she really goes at.
- **One hit.** Every game makes the beam and it hits that game's own Link. So her hits on another player's copy are not
  sent (`OnlySplitShots`).
- **The end of a beam.** 30 frames after the game sees its target hit; if a copy does not show that, at the beam's own
  limit of 110 frames.
- **Mirror Shield.** The fight follows whichever player's shield is in use (dungeons-boss.md "Mirror Shield state"). A player
  whose game sends no shield state (before 0.14.0) is not picked.
- `LICHII_COOP_BOSS_SISTERS_AIM=0` in the owner's game: her own Link only, as before. The fused Twinrova is not changed.
- Lines: `boss aim: the sisters go at ...`, `boss aim: Enemy_DungeonBoss_Kotake goes at P2 (nearest, ...)`,
  `...'s beam hit P2's copy here: not said`. **Not proven in a game.**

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

Built (build-boss-aim-0144, phases 1-3; `lichii/hook/coop_boss_ask.*`, tests/lichii/boss_ask_test.cpp): the owner's
rise goes out in the boss's samples for 10 s (object component 36, `ask`: the owner's rise count). In a copy's game
our event request wrap holds the copy's own request of one of that boss's scenes (this table) until its owner asked
within 10 s, at most 90 s (`boss ask: request '<setting>' of a boss copy: held / let through ...`); a scene our glue
asks itself because another game started it passes for 30 s (an Appear only in a stage, never in the boss's own room:
there the intro another game started is the door's cutscene); every other request passes untouched. When the owner
asked and the copy's flag has not risen within 1.5 s, the copy's IsRequestEvent is set through the game's own setter
(`CoopBrainState::Table::ForceAsk`, note `boss ask: IsRequestEvent set by us`), unless its own request already went
through for this ask. That flag is the module's own blackboard's, so it is not found on the boss's and no log has shown
it read or set: Gohma's Appear is therefore asked through our copy's own performer (`Director::AppearOwed`), so a
player who does not look up at her sees it too (by her wait as last read, `Director::NoteWait`: by then our copy already
plays the owner's scene animation, which says nothing of it). Every time of the ask book is our own steady clock
(`CoopEvery::NowUs`), never the server's: until fix-gohma-host-no-drop-scene-0152 the walk aged the marks by the
server's clock, so no mark ever went out and every copy's scene waited for its backstop or for its owner's state. Phase changes ride the same rule (the
sisters' merge, Ganon's bind); Bongo Bongo and Ganondorf have no phase-change `StartEvent`, so none. Phase 3: the
boss-asked settings left the scene name lists (`coop_boss_scenes.cpp` reads them from `kAskScenes` by
`kBossActors`); the 3 s intro branch is unchanged, as no boss that asks its own appear uses it (Gohma's room has the
shut-in flag). `LICHII_COOP_BOSS_ASK=0` turns gate, mark and forcing off.

Every wait of a copy for its owner's ask ends in one line with its reason (hold-reasons-a347). Let through: `boss: <setting>'s scene waited
N s for its owner: let through (owner asked | held too long | our scene glue asked it ...)`. Not started here: `boss:
<setting>'s scene waited N s for its owner: not started here: <why>`, where why is `the boss is ours now, our game
decides`, `the boss is gone from our game`, `our game stopped asking` (no ask for 10 s; the next ask waits its own full
time), `the session is over` or `the host loaded a save`. A repeat of an ask that was let through already is named `held
(its owner's last ask was used already)`; it is no wait of its own and gets no end line, unless the copy still asks
10 s after that ask: a wait starts then. An owner who dies or leaves needs no reason of its own: the server gives the
boss to another player's game (ours, or a new owner whose ask counts).

A Gerudo thief's catch (`Arrest`) is outside these rules (A272, 2026-12-24): it is the scene of the one Link she caught,
asked in the game her blow landed in. Before, a copy's catch was held 10 s, so the caught player stood free that long.
Her owner's catch also went out as an ask, because it raises the same `IsRequestEvent` as her death: for 10 s her copies'
defeat scene could pass before she was beaten, and their flag was set from outside. Now the gate passes a catch
untouched, and a thief's flag alone gives no mark; her death's mark comes from its request, which names the scene.
Covers all four thieves. The other catches that throw a player out (Wallmaster's) are not asked this way and were never
held. Read from the code and unit tests; not yet seen in a game.

## Fire rings (2026-12-22)

A multiplayer change of the fights (`ENHANCE_FIGHT`): only with the option on and two or more players in the fight; solo
and off are the game's own. A burning circle at a player's feet: 1.5 s warning that hurts nobody, 4.5 s of fire, then out.
A player who touches the fire loses hearts, and every other player who is up loses half a heart: King Dodongo 1 heart,
Volvagia 2, Twinrova 3, Ganon 4 for the one who touched. Two players who stand in the fire when it is counted both pay the
full amount. A player loses hearts to rings at most once in 3 s, all rings together: one who paid the half heart and walks
into a fire within 3 s pays nothing for it until the 3 s are over. No other fight has rings.

| Fight | Burns | At once | Next ring | Who touched | The others | Again |
|---|---|---|---|---|---|---|
| King Dodongo | 4.5 s | 1 | 15 s after one is out | 1 heart | 1/2 heart | no, once a ring |
| Volvagia | 4.5 s | 1 | 15 s after one is out | 2 hearts | 1/2 heart | no, once a ring |
| Twinrova | 4.5 s | 1 | 15 s after one is out | 3 hearts | 1/2 heart | no, once a ring |
| Ganon | 30 s | 3 | 5 s plus up to 5 s at random after one is placed | 4 hearts | 1/2 heart | yes, every 3 s in the fire |

- **Ganon's places:** the game that owns him picks a random player who is up and a place up to 6 m from them, 8 m or more
  from every other ring that warns or burns. No clear place: it looks again the next frame. The others are told the place
  (`BOSS_RING` place) and keep the same 5 s, so a new owner does too.
- **A player who comes in later:** the game that leads tells each of Ganon's rings again every 5 s, not in its last 5 s. A game
  that has it does nothing; one that has not shows it with its warning first and pays for it as everyone does. It ends for
  all with the leading game's (`BOSS_RING` cancelled). Not the short rings of the other fights.
- **Long flames:** a burning ring's flames are started anew every 4 s, the old start lapsing after 5 s. Not seen in a game:
  whether the floor flickers, and whether the game has effects and copy slots enough for three rings.
 Code: `lichii/hook/coop_boss_rings.{h,cpp}` (rules), `coop_boss_rings_game.{h,cpp}` (hook side).

- **What is shown:** the game's own burning floor of Twinrova (`Twinrova_Bullet_FireField`: effects `FireField_Omen`,
  `FireField_Start`, `FireField_End`, with the last two's sounds) on the pack's stand-in `CoopFx_FireRing`, which has its
  effect and sound users only. A pack without the stand-in: that game starts no ring and does not judge its own touch.
  The game's emit (main+0x440630) says nothing when it makes no effect (its user asleep, a file not loaded, no free event),
  so the director looks whether the effect runs on the stand-in's user, asks again every 0.1 s while it does not, and logs
  it (`CoopFx_FireRing: copy N: '<key>' found, emit n made its effect | made NO effect`, then at 0.5 s and 2 s, with where
  the actor and the user's root matrix are). While a ring's effect does not run in a game, that game judges no touch of its
  own and its Link is not hurt.
  One emit alone runs and shows nothing (two runs, 2026-12-24). The game makes such a field of 19 emits, one in the middle, 6
  round it at 2 m and 12 at 4 m, and after each writes size 1 (+0xd4), a matrix with the piece's own place (+0xe0) and the
  flags for both (`+0x1ac |= 0x28`) on the event the emit's handle names. `Director::PlaceRingPiece` does the same, and the log
  says `19 of 19 pieces placed`; a ring with no piece placed does not count as running. Not taken over: the node's ray to the
  ground under each piece (ours all lie at the ring's height) and its random wait before each. In the game only this field
  (main+0x2879fd0, +0x287a250), the foot effects (+0x5c3e50), the weather and area effects (+0x2658f80, +0x265c470) and one
  function not named (+0x7f09c0) write those three on what they emit. Of these we emit one more: `FootEffect`, which
  `LINK_EFFECT` plays on a player's copy with one bare emit; whether its dust is seen there has not been looked at.
- **Ice rings (Twinrova only, 2026-12-23):** the same ring from the game's own frozen floor (`Twinrova_Bullet_IceField`:
  `IceField_Omen`, `IceField_Start`, `IceField_End`) on the stand-in `CoopFx_IceRing`; same times, calm rule and hearts,
  and it does not freeze. Koume sends fire and Kotake ice, each only while she lives: the game that owns a sister places
  her rings, and a beaten sister's ring goes out with her. With both alive, and with the joined Twinrova, the kinds
  take turns, fire first; each game remembers the last one it saw in `BOSS_RING`. A game that came in
  later may not know it, so a turn that has not come after 5 s of calm (added up) is passed over and the other sister's
  ring comes. The other bosses send fire only.
- **When:** the game that owns the body which sends the ring's kind places it; the one that owns the first living body
  leads: it calls a ring off and says whether a touch counts. Every living body must have been in a known quiet animation
  (`MoodOf`: waiting, walking, flying about) for 0.5 s, not attacking, in no event. An animation not listed is not
  quiet. First ring 12 s into the fight, then the table above (none sooner than 5 s after one was called off). The calm rule holds for Ganon too, so his rings may
  come less often than every 5 to 10 s: not measured.
- **He attacks (changed 2026-12-25):** a ring that is up stays for its whole time and a touch costs the same as in a quiet
  moment. Before, it was free while he attacked and for 1 s after, so most rings cost nothing.
- **An opening starts:** a touch costs nobody anything until 1 s after it, so nobody pays for running in to hit him.
  `MoodOf` tells an opening by the animation's name, also while the boss still reads as attacking (that stays on after a
  hit he took): every boss down, stunned, hurt or in a chance time; King Dodongo breathing in (`Inhale*`, the moment for
  the bomb); Volvagia's head out of a hole (`Wait`); a sister tired, confused or cowering. With two sisters, either one's
  opening is enough. The sisters' beam is an attack, though it is sent back at them. An animation not listed, a boss not
  read for 0.5 s and a cutscene are free too.
- **Called off** in every game (`BOSS_RING` cancelled; a game whose own fight has no changes shows none) only by a cutscene, the option off, or the boss or sister that
  sends it gone; the end of the fight and a wipe forget it. The other games show the fire 0.2 s after the one that leads,
  so a call-off at the end of the warning lets no fire start there.
- **In the log** while a ring is up: `coop: ring N: touch costs|touch free: <boss> '<animation>' calm|busy|opening|not
  listed`, at each change. A touch costs from 1 s after the last `touch free`.
- **Heroes vs Villains:** a villain has no part: no ring is put at one, a villain is not hurt by one and cannot set one off.
- **Ganon's combos (when they come; not on this branch or its base):** never together with a ring (`coop_boss_one_at_a_time.h`): no ring starts from a combo's first move until its
  opening is over, and no combo starts while a ring is up. A touch in a combo would be free: its opening is his `Wait`.
- **Where:** at a player who is up, in the boss room and at one height for 0.3 s. One round place of 4 m with 1.8 s to
  walk out: any way out will do.
- **The touch:** each game judges its own Link (4 m, 1 m up or down, from 0.3 s into the fire, no opening) and asks
  (`BOSS_RING` ask); the game that owns the first living body has the last word by its own view of the boss (touched). Every
  game then hurts its own Link through the game's own hit; one the game refuses (his invincible frames just after another
  hit) is dropped, as any enemy's. Down, gone or in a cutscene: not hurt, not waited for.
- **Who touched:** the `touched` message carries its sender, the game that leads, not the player in the fire. So each game
  says it itself: its Link is in the fire when the touch is told, or it asked in the last second. That one pays the boss's
  hearts. A game that shows late or no flames: with no flames it pays nothing, also not the half heart; with late flames it
  pays when they burn, the amount fixed when the touch was told.
- **A touch told early (not yet seen in game):** a game whose own ring does not burn yet keeps the touch and loses its
  hearts when it does. A ring it never sees burn costs it nothing.
- **Hand-over, joiner, wipe:** the ring runs by itself in every game, so a new owner changes nothing; one who comes in
  later has no part in it; leaving the fight forgets it.
- **Try Again:** a wipe ends the option's fight in that game (`Attempt`): with our Link's visit to the boss room, and for
  Ganon, who has none, with a new body of his. The next try asks the server again, so alone it is the game's own fight.
- **Not seen in a game yet:** the drawn size of the fire and of the ice against the 4 m, and that the animation names read are the listed ones.
