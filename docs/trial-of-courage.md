# Trial of Courage (in Squadala!, new in 0.15.0)

Waves of enemies in an arena, alone or with the players in your game. Your story save is not changed: the run is played
from its own run file with a kit you pick, and at the end you go back to your story where you pressed Start.

Status (2026-12-17): on by default from 0.15.0. Each step is covered by unit tests; a whole run has not yet been seen
in a game from start to end. A report with your log helps (Report a problem).

## Starting a run

- **Alone:** the title's first page has a **Trial of Courage** row (no Host or Join needed). In a game: the - menu,
  Game rules > Game modes > Trial of Courage.
- **With others:** the host opens the same page. Everyone in the game who has not left the run goes with them. Every
  player needs the same version: 0.15.2 (protocol 31) plays only with 0.15.2.
- **Arena:** a sealed room the game itself uses for fights, or a circle in Hyrule Field at dusk (only a story file
  that has reached the field). The host (or you, alone) picks it before Start; during a run it is fixed.
- **Kit:** what you start with. The Starter kit is your first sword and shield and three hearts. Each other kit adds its
  gear, a first pick you own from the start, and a bonus on that weapon that grows with the party's level (levels 5, 9,
  13 and 17):
  - **Sword:** Spin Burst; your sword hits take more.
  - **Slingshot / Bow:** a slingshot with a full bag and Stone Seeds; as Adult Link a bow and Hawkeye Arrows.
  - **Bombs:** a small bomb bag (full) and Bomb Bloom; your bombs, and Bomb Bloom's, take more.
  - **Sticks / Hammer:** Deku Sticks and Heartwood Stick; as Adult Link the Megaton Hammer and Titan's Hammer.
  - **Magic:** a full magic meter, Din's Fire and Din's Ember; your magic comes back by itself.

  Level-up cards for your kit's weapon come up twice as often; no card is left out. The result shows each player's kit
  after their name, and so does the banner when someone joins a run that is on. Every player picks their own, a guest too; two may pick the same. It is fixed during a run, and **Rejoin run**
  brings you back with the kit you left with.
- **Shrines:** On or Off (on unless you turn it off), for the runs you start: the host's choice counts for everyone, so
  a guest has no such row. Off is `trial_shrines = off` in `coop-options.ini`. A run keeps what it began with.
- **Start run:** close the menu. Your game saves first, then goes to the title screen and loads the run file. If the
  game could not save (for example its autosave is off), there is no run and your story goes on: the chat says why.
  In an enemy form, Start run ends the form first: you go in as Link.
- Only one game mode at a time: Start is grey with Race mode or Heroes vs Villains on, and its help says why.

## The run

- Whoever is in the arena first reads who is still on the way ("Waiting for Saria"). Then a short countdown, then waves. The screen shows the wave, the time, the kills and the party's level bar.
- Some enemies are elites: more life, harder hits, more experience. An elite shows it with the enemy's own effect:
  a Torch Slug's eyes glow red, a Gibdo's or ReDead's eyes light up. Only these kinds can be elites.
- **Chests:** an elite that falls leaves a treasure chest where it fell, at most one a wave. Open it as any chest. It gives
  one level on a pick you already have, with no page to choose from, so nobody waits; with nothing left to raise it
  refills hearts and magic. Whoever opens it first gets it, and everyone reads who and what. Enemies cannot hurt you
  while it opens. A champion (waves 5, 15, 25...) leaves a big one: two levels. A chest nobody opens goes at the end of
  the next wave, or when a boss wave begins. An enemy form cannot open one: turn back into Link.
- **Momentum:** roll, side hop, back flip or jump strike close to an enemy without being hurt. Each one adds a level, up to
  5: wisps trail from your heels, a Bunny Hood with the level stands after your picks on the screen, and your picks fire
  up to 15 % sooner. A few seconds without such a move takes a level away; an enemy hit that hurts takes them all. The
  others see the wisps too. An enemy form has no Momentum. Three picks build on it: Goron Tumble, Full Stride and Sure
  Footing.
- A level up opens a pick screen with cards; enemies cannot hurt you while it is open.
  The others' world stands still meanwhile and their screen says who is choosing.
- **Pots:** four pots stand in a closed arena, eight in Hyrule Field. They drop what any pot
  drops: rupees, hearts, or what you are short of. The broken ones are back, elsewhere, every third wave,
  never at a boss wave. With a player on an older version in the run there are none.
  From wave 4 on, now and then one holds a power for the player who breaks it by a hit or a throw: a fairy fills
  the life of everyone standing (a fallen player stays down), a Deku flash stuns the enemies nearby, Din's flare sets
  them alight. At most one of the pots standing has one.
- **Shrines** (when the host has them on): every third wave (3, 6, 9 and so on, never a boss wave) a lit torch stands far
  off in the arena. Stand by it to fill it: about 8 seconds alone, faster with others beside you. Step away and it holds
  for 3 seconds, then falls. The screen shows its name and how full it is. When it is full the torch goes out and
  everyone in the run gets its blessing until the run ends, wherever they stood: **Power** (hits +6 %), **Guard** (damage
  taken -5 %), **Haste** (abilities 4 % faster), each up to 5 times, or **Vigor** (+1 heart, up to 3 times). One nobody
  fills is gone when the next ones come or a boss wave starts. A friend who joins later has the blessings given so far.
- Every 10th wave is a boss wave.
- A player who falls can be revived by the others. When nobody in the arena is standing, the run is over.
- **End run** (on the Trial of Courage page) gives up at any time.

## Players coming and going

- The arena counts its players at the start of each wave. That count sizes the wave (how many enemies, how many
  bosses) and the experience the next level needs. A level already under way keeps the need it began with.
- A player who picks **Leave run**, or whose game or connection drops, is out of the run at once: nobody waits for
  them and they do not count as standing. Their enemies of this wave are handed over as usual; the next wave is planned
  for the players still there, so it is smaller and the level bar fills faster.
- A player who falls and is not revived watches a standing player (A shows the next one) and is back up beside one
  at the next wave's start, with 3 hearts. A boss wave lasts until its boss is down, at most 3 minutes.
- A friend who joins the game while a run is on is not pulled into it: a banner says which wave it is at, at most three
  times, and their story goes on. **Join run** (Game rules > Game modes > Trial of Courage) saves, goes to the title
  screen and brings them to the arena with their kit. They cannot be hurt until the next wave starts; from then
  on they are in the run, with the picks of the party's newest 5 levels. That wave was sized without them; the one after
  counts them. Again takes everyone in the game along, as Start run does.
- A player who left (**Leave run**, or a lost connection) can pick **Rejoin run** on the Trial of Courage page. They
  come in at the next wave with a fresh kit and their own picks, and pick only for the levels reached since (the newest 5 at most).
  Closing the game loses the kept picks: they then get the picks of the party's newest 5 levels.
- When the host's game closes and the session names a new host, that player's game carries the run on: same wave,
  same clock.
- When the host is gone and nobody carries the run on (after 10 seconds without the host), or your own connection is
  lost, the run ends with its result. 20 seconds later, or at once with **Back**, you are back in your story file.
- **Start hosting** cannot be picked during a run.
- Records count the most players the run had: a run of 4 that ends with 1 is a 4-player record.
- Split-screen seats count as players in the arena with their PC.
- Solo: nothing here changes a solo run.

## The end

- The result shows the wave, the time and the kills, and says when it is a new record. The card also counts the shrines
  the run filled. The host (or you, playing alone) presses **A** for **Again**, another run from the same story save, or
  **B** for **Back**. A guest's **A** closes the card and **B** takes only that guest back. The Trial of Courage page has
  the same choices.
- Then everyone goes back to the story file they left: the same save, the same place, the same items as before the run.

## Feats

- The last row of the Trial of Courage page is **Feats**: goals of your own, each with how far you are ("6 / 10") or
  **Done**. It can be read on the title, in a run and as a guest.
- The goals: reach wave 5, 10, 20 and 30; defeat 1000 and 5000 enemies; wave 10 without falling; wave 5 in three
  arenas; party level 15 in a run; a pick at its top level; a combo; defeat 300 Stalchildren, 100 Wolfos and 50 elites;
  beat 5 boss waves. The last four are counted by the host's game: they stand still in a run of a host on a version before
  them.
- A goal of one run needs the whole run: in the arena from wave 1 on. The enemies the party defeats while you are in the
  arena add up over all your runs, also when you joined late or left early.
- A feat that is done says so once on the banner and on the run's result card, and stays done.
- Two feats give you something in every run from the next one on: **Reach wave 10** one more reroll, **Defeat 1000
  enemies** a bottled fairy at the start. The others are a mark on the list. Each row's help says what it gives. Nothing
  you had before waits for a feat.
- **Feat rewards** on the same page is your own switch: *Earned* (a feat gives its reward once it is done) or *All open*
  (you have every reward without the feats; they still count). It is `trial_feat_rewards = all` in `coop-options.ini`.
- Each player's game keeps its own in `coop-trial-records.txt` (beside `coop-options.ini`), with the records. Nobody
  else sees it. Split-screen players share the PC's feats; "without falling" looks at the first player's Link.

## Turning it off

Set `LICHII_COOP_TRIAL=0` before starting the game: the Trial of Courage rows are gone, Start is refused, and your game
never follows a host's run.
